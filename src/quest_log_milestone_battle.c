#include "global.h"
#include "gflib.h"
#include "task.h"
#include "sprite.h"
#include "window.h"
#include "text.h"
#include "string_util.h"
#include "trig.h"
#include "pokemon.h"
#include "pokeball.h"
#include "trainer_pokemon_sprites.h"
#include "battle.h"
#include "battle_anim.h"
#include "battle_main.h"
#include "battle_interface.h"
#include "battle_bg.h"
#include "battle_gfx_sfx_util.h"
#include "field_effect.h"
#include "decompress.h"
#include "graphics.h"
#include "new_menu_helpers.h"
#include "scanline_effect.h"
#include "overworld.h"
#include "region_map.h"
#include "event_data.h"
#include "script.h"
#include "data.h"
#include "m4a.h"
#include "util.h"
#include "constants/rgb.h"
#include "constants/songs.h"
#include "constants/pokemon.h"
#include "constants/battle.h"
#include "constants/quest_log.h"
#include "constants/moves.h"
#include "constants/opponents.h"
#include "quest_log.h"
#include "text_window.h"
#include "menu.h"
#include "strings.h"
#include "quest_log_milestones.h"
#include "quest_log_milestone_battle.h"

// A minimal, non-battle-engine recreation of one QuestLogMilestone moment. Fully takes over
// the screen (own BG/VBlank setup, same pattern as diploma.c's CB2_ShowDiploma) rather than
// overlaying on the live field screen — the field's own BG/palette VRAM is already in active
// use, so drawing on top of it without taking ownership corrupts it.

enum
{
    STATE_INIT_SCREEN,
    STATE_LOAD_GFX,
    STATE_CREATE_SPRITES_AND_UI,
    STATE_WAIT_FADE_IN,
    STATE_THROW_BALL,
    STATE_WAIT_BALL_RELEASE,
    STATE_BALL_ARC,
    STATE_CATCH_PAUSE,
    STATE_CATCH_SHRINK,
    STATE_CATCH_BOUNCE,
    STATE_SHOW_TEXT,
    STATE_WAIT_INPUT,
    STATE_FADE_OUT,
    STATE_WAIT_FADE_OUT,
    STATE_CLEANUP,
};

// Real battle uses all 4 BG slots (gBattleBgTemplates, battle_bg.c): 0 = message box, 3 =
// terrain, and 1/2 are NOT extra visible layers -- they're scratch space several move-animation
// commands (Cmd_monbg/Cmd_clearmonbg in particular, used by MOVE_TACKLE's own script) briefly
// render a battler sprite's pixels onto directly, for effects like "duck behind the scenery."
// Confirmed live: this scene originally put its own terrain on hardware BG slot 1, so
// Cmd_monbg's scratch writes landed squarely on top of the real terrain graphic, corrupting it.
// Matching real battle's own slot assignments exactly -- terrain on 3, with 1/2 reserved as
// hidden (never ShowBg'd) scratch space with their own dedicated, non-overlapping VRAM regions
// (see sMilestoneBgTemplates below) -- gives Cmd_monbg somewhere harmless to write instead.
enum
{
    BG_MILESTONE_TEXT = 0,
    BG_MILESTONE_TERRAIN = 3,
};

enum
{
    WIN_MILESTONE_TEXT,
    WIN_MILESTONE_HEADER, // "Previously on your quest...N" bar — only shown in playback mode
    WIN_MILESTONE_COUNT,
};

// battlerId 0 (player slot) is left untouched/unused; only battlerId 1 (opponent slot) gets a
// real healthbox. Both slots still need a valid gBattlerPositions entry because
// BattleLoadAllHealthBoxesGfxAtOnce (singles path) loads sheets for battler indexes 0 and 1
// unconditionally.
#define MILESTONE_BATTLER_ID B_POSITION_OPPONENT_LEFT

#define tState            data[0]
#define tTimer            data[1]
#define tMonSpriteId      data[2]
#define tTrainerSpriteId  data[3]
#define tMilestoneId      data[4]
#define tBallSpriteId     data[5]
#define tShrinkDelta      data[6]
#define tHealthboxSpriteId data[7]
#define tPlaybackMode     data[8]
#define tRemainingCount   data[9] // "Previously on your quest...N" — only meaningful in playback mode
#define tTextRevealTimer  data[10] // counts down to the timed textbox reveal, independent of tState
#define tTextShown        data[11] // guards against showing the recap text a second time
#define tAbortPlayback    data[12] // TRUE if B (not A) was pressed to skip -- see STATE_CLEANUP

// Matches sBattlerCoords[single battle][B_POSITION_OPPONENT_LEFT] in battle_anim_mons.c — the
// real per-species Y position is this base plus gMonFrontPicCoords[species].y_offset, minus
// gEnemyMonElevation[species] (see GetBattlerSpriteFinal_Y), applied in STATE_CREATE_SPRITES_AND_UI.
#define MILESTONE_MON_BASE_X 176
#define MILESTONE_MON_BASE_Y 40
// Not sBattlerCoords[single][B_POSITION_PLAYER_LEFT] (72,80) — reshow_battle_screen.c's
// CreateBattlerSprite special-cases BATTLE_TYPE_STARTER with a hardcoded position (0x50, matching
// (8 - gTrainerBackPicCoords[gender].size) * 4 + 80 = 80 for Red/Leaf's size=8), shared verbatim
// with the Safari and Old Man Tutorial cases. That's the position a real starter-catch battle
// actually places the player at.
#define MILESTONE_TRAINER_X 80
#define MILESTONE_TRAINER_Y 80

// Tracks the ball-open helper tasks so a mid-skip can force them down instead of leaking them.
static EWRAM_DATA u8 sMilestoneParticleTaskId = 0xFF;
static EWRAM_DATA u8 sMilestoneFadeTaskId = 0xFF;

static EWRAM_DATA u8 sPendingMilestoneId = 0;
// FALSE (live popup from a map script) vs TRUE (one step in an ongoing Continue recap, launched
// by quest_log.c's QLPlayback_GotoCurrentEntry) — read into the task's own tPlaybackMode field by
// CB2_QuestLogMilestoneSceneInit, same copy pattern as sPendingMilestoneId -> tMilestoneId below.
static EWRAM_DATA bool8 sPendingMilestonePlaybackMode = FALSE;
static EWRAM_DATA u8 sPendingMilestoneRemainingCount = 0;
// ARRAY (sPendingMilestoneId is a real questLogMilestones[] index, the original/only meaning
// before this field existed) vs SCENE (sPendingMilestoneId is really a questLog[] scene index,
// launched via LaunchQuestLogBattleSceneForPlayback -- a battle-type normal quest log scene, e.g.
// a wild encounter, with no QuestLogMilestoneDef of its own). Encoded into the task's own
// tMilestoneId high byte by CB2_QuestLogMilestoneSceneInit; only
// Task_QuestLogBattleMilestoneScene's own top-of-function milestone/def resolution needs to
// decode it -- everything downstream in that function just uses the resolved pointers, and
// Task_QuestLogMilestoneScene (the starter-catch scene) never sees SCENE source at all, so its
// own tMilestoneId usage is unaffected.
#define QL_MILESTONE_SOURCE_ARRAY 0
#define QL_MILESTONE_SOURCE_SCENE 1
static EWRAM_DATA u8 sPendingMilestoneSource = QL_MILESTONE_SOURCE_ARRAY;

static const struct BgTemplate sMilestoneBgTemplates[] =
{
    {
        // Matches gBattleBgTemplates[0] exactly — reusing the real battle textbox graphic,
        // which was compressed assuming this exact char/map base.
        .bg = BG_MILESTONE_TEXT,
        .charBaseIndex = 0,
        .mapBaseIndex = 24,
        .screenSize = 2,
        .paletteMode = 0,
        .priority = 0,
        .baseTile = 0x000,
    },
    {
        // Matches gBattleBgTemplates[1] exactly — never ShowBg'd, exists purely so
        // Cmd_monbg/Cmd_clearmonbg (see BG_MILESTONE_TEXT/TERRAIN's own enum comment above) has
        // its own dedicated, non-overlapping VRAM region to scratch-write into instead of
        // colliding with a layer this scene actually displays.
        .bg = 1,
        .charBaseIndex = 1,
        .mapBaseIndex = 28,
        .screenSize = 2,
        .paletteMode = 0,
        .priority = 0,
        .baseTile = 0x000,
    },
    {
        // Matches gBattleBgTemplates[2] exactly — the other Cmd_monbg scratch slot.
        .bg = 2,
        .charBaseIndex = 1,
        .mapBaseIndex = 30,
        .screenSize = 1,
        .paletteMode = 0,
        .priority = 1,
        .baseTile = 0x000,
    },
    {
        // Matches gBattleBgTemplates[3] exactly — the terrain layer LoadBattleTerrainGfx-style
        // code assumes this char/map base. (charBaseIndex 3 was tried as a fix for Cmd_monbg's
        // own VRAM collision below and reverted -- it broke the starter-catch scene instead: real
        // battle's own BG1/BG2 overflow into this exact block relies on real terrain graphics
        // leaving their own first ~128 tiles blank, and separately, THIS block needs block 3
        // free beside it as terrain's own overflow margin. Moving terrain into block 3 traded one
        // collision for the other. See IsMilestoneMoveAnimSafe's own comment for the conclusion.)
        .bg = BG_MILESTONE_TERRAIN,
        .charBaseIndex = 2,
        .mapBaseIndex = 26,
        .screenSize = 1,
        .paletteMode = 0,
        .priority = 3,
        .baseTile = 0x000,
    },
};

static const struct WindowTemplate sMilestoneWindowTemplates[WIN_MILESTONE_COUNT + 1] =
{
    [WIN_MILESTONE_TEXT] =
    {
        // Same position/size as quest_log.c's own WIN_DESCRIPTION (DESC_WIN_WIDTH/DESC_WIN_HEIGHT
        // there — 30x6, tilemapTop 14), so CopyDescriptionWindowTiles (made public below) draws
        // the exact same bordered box graphic real quest log recap scenes use for their own
        // message box, instead of a plain flat fill that looked out of place next to them.
        .bg = BG_MILESTONE_TEXT,
        .tilemapLeft = 0,
        .tilemapTop = 14,
        .width = 30,
        .height = 6,
        .paletteNum = 15,
        .baseBlock = 0x090,
    },
    [WIN_MILESTONE_HEADER] =
    {
        // Matches quest_log.c's own sWindowTemplates[WIN_TOP_BAR] position/palette exactly — same
        // bar real recap playback shows above every normal scene, kept consistent across a
        // milestone step. baseBlock is NOT copied from quest_log.c's own 0x0e9, though — that
        // value only avoids colliding with quest_log.c's OWN other windows, not this scene's.
        // WIN_MILESTONE_TEXT occupies tiles [0x090, 0x090 + 30*6) = [0x090, 0x144). 0x144 is the
        // first free block after WIN_MILESTONE_TEXT's own range.
        .bg = BG_MILESTONE_TEXT,
        .tilemapLeft = 0,
        .tilemapTop = 0,
        .width = 30,
        .height = 2,
        .paletteNum = 15,
        .baseBlock = 0x144,
    },
    [WIN_MILESTONE_COUNT] = DUMMY_WIN_TEMPLATE,
};

static void CB2_QuestLogMilestoneSceneInit(void);
static void CB2_QuestLogMilestoneSceneMain(void);
static void VBlankCB_QuestLogMilestoneScene(void);
static void Task_QuestLogMilestoneScene(u8 taskId);
static void Task_QuestLogBattleMilestoneScene(u8 taskId);

// Matches quest_log.c's own sTextColors[] exactly (used for both its WIN_TOP_BAR and
// WIN_DESCRIPTION text) — shared here by WIN_MILESTONE_TEXT and WIN_MILESTONE_HEADER, which now
// both use the same GetTextWindowPalette(4) palette (see STATE_LOAD_GFX).
static const u8 sDefaultTextColors[3] = { TEXT_DYNAMIC_COLOR_6, TEXT_COLOR_WHITE, TEXT_DYNAMIC_COLOR_3 };

// Same shape/size as gOamData_BattlerPlayer (the real battle's own trainer-back-sprite OAM),
// but non-affine — this scene has no affine matrix slot allocated for it (real battle sets
// that up as part of its own init sequence), so affine mode would leave the sprite unrenderable.
static const struct OamData sOamData_TrainerNonAffine =
{
    .shape = SPRITE_SHAPE(64x64),
    .size = SPRITE_SIZE(64x64),
};

// Main entry point. Reads the milestone ID from VAR_0x8004 (same convention every other
// argument-taking special in this codebase uses). The first time a given milestone is
// triggered, commits whatever the most recent qualifying battle captured
// (gLatestBattleMilestoneData) into that milestone's permanent save slot — every call after
// that is a pure re-render from the already-saved data.
// Commits gLatestBattleMilestoneData into this milestone's save slot the first time it's reached.
// The recap scene itself only plays back later, via quest-log Continue.
void TriggerQuestLogMilestone(void)
{
    u8 milestoneId = VarGet(VAR_0x8004);
    const struct QuestLogMilestoneDef *def;

    // Guard against an out-of-range or never-defined milestone ID.
    if (milestoneId >= NUM_QUEST_LOG_MILESTONES)
        return;

    def = GetMilestoneDef(milestoneId);
    if (def->text == NULL)
        return;

    if (!IsMilestoneUnlocked(milestoneId)
     && (def->type == MILESTONE_TYPE_STARTER_CATCH || def->type == MILESTONE_TYPE_BATTLE))
    {
        UnlockMilestone(milestoneId, &gLatestBattleMilestoneData);
    }
}

// Launches an already-unlocked milestone as one step in an ongoing Continue recap, called from
// quest_log.c's QLPlayback_GotoCurrentEntry instead of via the VAR_0x8004/special convention
// TriggerQuestLogMilestone uses (that convention is script-only). No capture/commit check here —
// quest_log.c only ever calls this for milestones its own merged playback order already found
// unlocked, so this is always a pure re-render.
void LaunchQuestLogMilestoneForPlayback(u8 milestoneId, u8 remainingCount)
{
    sPendingMilestoneId = milestoneId;
    sPendingMilestoneSource = QL_MILESTONE_SOURCE_ARRAY;
    sPendingMilestonePlaybackMode = TRUE;
    sPendingMilestoneRemainingCount = remainingCount;
    LockPlayerFieldControls();
    SetMainCallback2(CB2_QuestLogMilestoneSceneInit);
}

// Same idea, but for a battle-type normal quest log scene (QL_START_BATTLE_SNAPSHOT) instead of a
// fixed milestone slot -- see QL_MILESTONE_SOURCE_SCENE's own comment above. sceneIndex is a real
// index into gSaveBlock1Ptr->questLog[], resolved via QL_GetSceneBattleSnapshot instead of
// GetMilestone. Always playback mode -- a battle-type scene only ever gets rendered during a
// Continue recap, never live via the VAR_0x8004/special convention (there's no script trigger for
// "just caught a wild mon", it's captured automatically).
void LaunchQuestLogBattleSceneForPlayback(u8 sceneIndex, u8 remainingCount)
{
    sPendingMilestoneId = sceneIndex;
    sPendingMilestoneSource = QL_MILESTONE_SOURCE_SCENE;
    sPendingMilestonePlaybackMode = TRUE;
    sPendingMilestoneRemainingCount = remainingCount;
    LockPlayerFieldControls();
    SetMainCallback2(CB2_QuestLogMilestoneSceneInit);
}

static void QuestLogMilestoneSceneReset(void)
{
    ResetSpriteData();
    ResetPaletteFade();
    FreeAllSpritePalettes();
    ResetTasks();
    ScanlineEffect_Stop();
}

// Quest log recap playback doesn't tint palettes automatically — fieldmap.c's tileset loaders
// opt into it explicitly per call site via ApplyGlobalTintToPaletteEntries/
// ApplyGlobalTintToPaletteSlot, keyed off gGlobalFieldTintMode. This scene loads its own palettes
// directly (LoadCompressedPalette et al., none of which check that global), so without this it
// would render in full color even when triggered mid-recap, breaking the monochrome/sepia look of
// the surrounding flashback. Called after every point new palette data gets loaded, re-tinting
// each time — cheap, and idempotent on colors already tinted.
//
// Only the "flashback content" gets tinted: the terrain (BG slots 2-14) and every OBJ sprite
// (mon, trainer, ball, particles, healthbox/healthbar). The UI chrome — this scene's own textbox
// (BG slots 0-1) and the "Previously on your quest" header (BG slot 15) — stays in full color,
// matching real recap playback: the header/message box you see over a normal scene are their own
// normal color while the reconstructed map underneath goes gray (confirmed from an in-game
// screenshot of normal playback).
//
// QL_TINT_BACKUP_GRAYSCALE is treated the same as QL_TINT_GRAYSCALE (skipping the backup step
// QuestLog_BackUpPalette does): that backup exists so normal recap playback can restore true color
// for one specific later scene, but this scene rebuilds its whole screen from scratch every time
// it runs and hands control back afterward, so there's nothing here that ever needs restoring.
static void ApplyQuestLogTintIfNeeded(void)
{
    void (*tint)(u16 *, u16);

    switch (gGlobalFieldTintMode)
    {
    case QL_TINT_GRAYSCALE:
    case QL_TINT_BACKUP_GRAYSCALE:
        tint = TintPalette_GrayScale;
        break;
    case QL_TINT_SEPIA:
        tint = TintPalette_SepiaTone;
        break;
    default:
        return;
    }

    tint(&gPlttBufferUnfaded[BG_PLTT_ID(2)], 13 * 16);  // terrain (BG 2-4) plus any unused BG slots up to 14
    tint(&gPlttBufferUnfaded[OBJ_PLTT_ID(0)], 16 * 16); // every OBJ sprite this scene uses

    // LoadCompressedPalette/LoadPalette/etc. all write gPlttBufferUnfaded AND gPlttBufferFaded
    // immediately and unconditionally (palette.c) — gPlttBufferFaded is the one TransferPlttBuffer
    // actually copies to hardware each VBlank. Tinting only gPlttBufferUnfaded happened to work
    // for the scene's initial palette loads because BeginNormalPaletteFade's active fade-in
    // re-derives gPlttBufferFaded from gPlttBufferUnfaded every frame regardless — but any palette
    // loaded later, with no fade in progress (the ball, its open-particles), never gets that
    // re-sync, so it stayed in full color despite gPlttBufferUnfaded itself being correctly
    // tinted. Copying the whole buffer into gPlttBufferFaded, same as what
    // ApplyGlobalTintToPaletteEntries (fieldmap.c) itself does, fixes both cases uniformly — the
    // untouched textbox/header ranges just copy their own already-correct full-color values.
    CpuCopy16(gPlttBufferUnfaded, gPlttBufferFaded, PLTT_SIZE);
}

// Shows the same "Previously on your quest...N" bar real recap playback draws above every normal
// scene (quest_log.c's DrawPreviouslyOnQuestHeader), so a milestone step looks consistent with the
// rest of the recap instead of just showing this scene's own textbox with no framing. Only the top
// bar — DrawPreviouslyOnQuestHeader's bottom bar/description windows sit at the same rows this
// scene's own WIN_MILESTONE_TEXT already occupies (14-19 vs 15-18), so showing both would overlap;
// this scene's own recap text already serves the same purpose the description bar would. The
// GetTextWindowPalette(4) load already happened in STATE_LOAD_GFX (shared with WIN_MILESTONE_TEXT).
static void DrawMilestoneQuestLogHeader(u8 remainingCount)
{
    FillWindowPixelRect(WIN_MILESTONE_HEADER, 15, 0, 0,
        sMilestoneWindowTemplates[WIN_MILESTONE_HEADER].width * 8,
        sMilestoneWindowTemplates[WIN_MILESTONE_HEADER].height * 8);

    StringExpandPlaceholders(gStringVar4, gText_QuestLog_PreviouslyOnYourQuest);
    // Scene numbers count from N to 0, 0 being where the player saved — same convention
    // DrawPreviouslyOnQuestHeader itself uses.
    if (remainingCount != 0)
    {
        ConvertIntToDecimalStringN(gStringVar1, remainingCount, STR_CONV_MODE_LEFT_ALIGN, 1);
        StringAppend(gStringVar4, gStringVar1);
    }

    AddTextPrinterParameterized4(WIN_MILESTONE_HEADER, FONT_NORMAL, 2, 2, 1, 2, sDefaultTextColors, 0, gStringVar4);
    PutWindowTilemap(WIN_MILESTONE_HEADER);
    CopyWindowToVram(WIN_MILESTONE_HEADER, COPYWIN_FULL);
}

static void CB2_QuestLogMilestoneSceneInit(void)
{
    u8 taskId;
    // Both task functions' own state enums start their first state at 0, so STATE_INIT_SCREEN
    // (this file's shared name for that first value) works as the initial tState regardless of
    // which one gets created below.
    TaskFunc sceneTask;

    if (sPendingMilestoneSource == QL_MILESTONE_SOURCE_SCENE)
    {
        // A battle-type normal quest log scene has no QuestLogMilestoneDef of its own --
        // GetMilestoneDef(sPendingMilestoneId) here would read the wrong array (sPendingMilestoneId
        // is really a questLog[] scene index, not a milestone ID) -- always the battle scene.
        sceneTask = Task_QuestLogBattleMilestoneScene;
    }
    else
    {
        const struct QuestLogMilestoneDef *def = GetMilestoneDef(sPendingMilestoneId);
        sceneTask = (def->type == MILESTONE_TYPE_BATTLE) ? Task_QuestLogBattleMilestoneScene : Task_QuestLogMilestoneScene;
    }

    QuestLogMilestoneSceneReset();
    ResetAllPicSprites();
    taskId = CreateTask(sceneTask, 0);
    gTasks[taskId].tState = STATE_INIT_SCREEN;
    // High byte carries the source (QL_MILESTONE_SOURCE_ARRAY/_SCENE) -- see that constant's own
    // comment. Only Task_QuestLogBattleMilestoneScene's own top-of-function resolution decodes
    // it; Task_QuestLogMilestoneScene never receives SCENE source, so its own plain read of this
    // same field is unaffected.
    gTasks[taskId].tMilestoneId = sPendingMilestoneId | (sPendingMilestoneSource << 8);
    gTasks[taskId].tPlaybackMode = sPendingMilestonePlaybackMode;
    gTasks[taskId].tRemainingCount = sPendingMilestoneRemainingCount;
    SetMainCallback2(CB2_QuestLogMilestoneSceneMain);
}

static void CB2_QuestLogMilestoneSceneMain(void)
{
    RunTasks();
    RunTextPrinters();
    AnimateSprites();
    BuildOamBuffer();
    UpdatePaletteFade();
}

static void VBlankCB_QuestLogMilestoneScene(void)
{
    LoadOam();
    ProcessSpriteCopyRequests();
    TransferPlttBuffer();
}

// Copied from quest_log.c's own private sQuestLogTextLineYCoords -- indexed by newline count, so
// a shorter description sits vertically centered in the (now taller, see sMilestoneWindowTemplates
// above) message box instead of hugging its top edge. Only valid together with a window matching
// quest_log.c's own DESC_WIN_HEIGHT (6), which WIN_MILESTONE_TEXT above now does.
static const u8 sMilestoneTextLineYCoords[] = {17, 10, 3};

// Shared by both scene types below: reveals the recap textbox (the real bordered box graphic,
// via CopyDescriptionWindowTiles -- made public in quest_log.c -- not a plain flat fill, and not
// leftover heap garbage from whatever map was loaded before this scene either) and shows the
// already-expanded text instantly (speed 0), matching the original quest log's own
// DrawSceneDescription (quest_log.c) -- confirmed that's how it's always actually behaved, not
// scrolling in like a normal dialogue box despite this scene originally being built to type it
// out. Callers fill gStringVar1-3 and call StringExpandPlaceholders into gStringVar4 themselves
// first, since the two scenes need different numbers of placeholders.
static void DrawMilestoneRecapTextbox(const u8 *text)
{
    u16 i;
    u8 numLines = 0;

    for (i = 0; i < 0x100 && text[i] != EOS; i++)
    {
        if (text[i] == CHAR_NEWLINE)
            numLines++;
    }
    // Clamp in case a future text has more lines than this table has entries.
    if (numLines >= ARRAY_COUNT(sMilestoneTextLineYCoords))
        numLines = ARRAY_COUNT(sMilestoneTextLineYCoords) - 1;

    CopyDescriptionWindowTiles(WIN_MILESTONE_TEXT);
    AddTextPrinterParameterized4(WIN_MILESTONE_TEXT, FONT_NORMAL, 2, sMilestoneTextLineYCoords[numLines], 1, 0,
        sDefaultTextColors, 0, text);
    PutWindowTilemap(WIN_MILESTONE_TEXT);
    CopyWindowToVram(WIN_MILESTONE_TEXT, COPYWIN_FULL);
}

// Clamps a stale/corrupted ballId before it's used as an array index.
static u8 GetMilestoneBallId(struct QuestLogMilestone *milestone)
{
    return (milestone->ballId < POKEBALL_COUNT) ? milestone->ballId : BALL_POKE;
}

static void ShowMilestoneRecapText(struct QuestLogMilestone *milestone, const struct QuestLogMilestoneDef *def)
{
    StringCopy(gStringVar1, milestone->nickname);
    StringExpandPlaceholders(gStringVar4, def->text);
    DrawMilestoneRecapTextbox(gStringVar4);
}

static void Task_QuestLogMilestoneScene(u8 taskId)
{
    struct Task *task = &gTasks[taskId];
    struct QuestLogMilestone *milestone = GetMilestone(task->tMilestoneId);
    const struct QuestLogMilestoneDef *def = GetMilestoneDef(task->tMilestoneId);

    // Reveals the textbox ~0.5s after the scene's own fade-in completes (tTextRevealTimer is
    // armed in STATE_WAIT_FADE_IN below) rather than only at the very end of the throw/catch
    // sequence — matches how the normal quest log's own message box appears a beat after a scene
    // loads, instead of sitting there the whole time waiting for the animation to finish.
    if (task->tTextRevealTimer > 0)
    {
        if (--task->tTextRevealTimer == 0)
        {
            ShowMilestoneRecapText(milestone, def);
            task->tTextShown = TRUE;
        }
    }

    // Matches normal quest log recap playback's own "press A/B to skip this scene" behavior
    // (QL_HandleInput, quest_log.c) -- only during playback (a live, first-time unlock always
    // plays in full), and only once the scene has actually faded in and is doing something worth
    // skipping. A and B aren't the same there, though: A (DoSceneEndTransition) skips just this
    // scene and moves to the next entry, while B (DoSkipToEndTransition) abandons the rest of the
    // whole recap and jumps straight to the final "saved game" scene. tAbortPlayback records
    // which one was pressed so STATE_CLEANUP can call the matching QuestLog_AdvancePlayhead_/
    // QuestLog_AbortPlayback_. Either way, cuts straight to the same fade-out STATE_WAIT_INPUT
    // already uses, showing the recap text first if the timed reveal above hasn't fired yet, so
    // skipping early never means missing what the milestone actually says.
    if (task->tPlaybackMode && task->tState >= STATE_WAIT_FADE_IN && task->tState < STATE_WAIT_INPUT
     && JOY_NEW(A_BUTTON | B_BUTTON))
    {
        if (!task->tTextShown)
        {
            ShowMilestoneRecapText(milestone, def);
            task->tTextShown = TRUE;
        }
        task->tAbortPlayback = JOY_NEW(B_BUTTON);
        BeginNormalPaletteFade(PALETTES_ALL, 0, 0, 16, RGB_BLACK);
        task->tState = STATE_FADE_OUT;
    }

    switch (task->tState)
    {
    case STATE_INIT_SCREEN:
        // Discard any stale tracker from a previous scene instance.
        sMilestoneParticleTaskId = 0xFF;
        sMilestoneFadeTaskId = 0xFF;
        // Nothing may touch VRAM/OAM/PLTT until VBlank is off, otherwise the still-running
        // field VBlank ISR races these writes and corrupts VRAM.
        SetVBlankCallback(NULL);
        DmaClearLarge16(3, (void *)VRAM, VRAM_SIZE, 0x1000);
        DmaClear32(3, (void *)OAM, OAM_SIZE);
        DmaClear16(3, (void *)PLTT, PLTT_SIZE);
        SetGpuReg(REG_OFFSET_DISPCNT, 0);
        ResetBgsAndClearDma3BusyFlags(0);
        InitBgsFromTemplates(0, sMilestoneBgTemplates, ARRAY_COUNT(sMilestoneBgTemplates));
        ChangeBgX(BG_MILESTONE_TEXT, 0, BG_COORD_SET);
        ChangeBgY(BG_MILESTONE_TEXT, 0, BG_COORD_SET);
        ChangeBgX(BG_MILESTONE_TERRAIN, 0, BG_COORD_SET);
        ChangeBgY(BG_MILESTONE_TERRAIN, 0, BG_COORD_SET);
        InitWindows(sMilestoneWindowTemplates);
        DeactivateAllTextPrinters();
        SetGpuReg(REG_OFFSET_DISPCNT, DISPCNT_OBJ_1D_MAP | DISPCNT_OBJ_ON);
        ShowBg(BG_MILESTONE_TEXT);
        ShowBg(BG_MILESTONE_TERRAIN);
        task->tState = STATE_LOAD_GFX;
        break;

    case STATE_LOAD_GFX:
    {
        const u32 *terrainTiles, *terrainMap, *terrainPal;

        // Message box: a plain solid-color fill, matching the normal quest log's own recap
        // textbox/header style exactly (quest_log.c's DrawPreviouslyOnQuestHeader/DrawSceneDescription
        // — no decorative frame graphic at all, just FillWindowPixelRect + text over
        // GetTextWindowPalette(4)) rather than the real battle textbox's bordered frame, which
        // looked out of place among the surrounding, plainer quest log recap scenes. No tile/
        // tilemap load needed for a plain fill — InitWindows already gave WIN_MILESTONE_TEXT and
        // WIN_MILESTONE_HEADER their own tile ranges, and their own PutWindowTilemap/
        // CopyWindowToVram calls stamp the fill+text directly, same as quest_log.c's own windows.
        LoadPalette(GetTextWindowPalette(4), BG_PLTT_ID(15), PLTT_SIZE_4BPP);

        // Terrain — driven entirely by this milestone's own explicit battleTerrain value, not
        // any live battle state.
        GetBattleTerrainGfxPtrs(def->battleTerrain, &terrainTiles, &terrainMap, &terrainPal);
        LZDecompressVram(terrainTiles, (void *)BG_CHAR_ADDR(2));
        LZDecompressVram(terrainMap, (void *)BG_SCREEN_ADDR(26));
        LoadCompressedPalette(terrainPal, BG_PLTT_ID(2), 3 * PLTT_SIZE_4BPP);

        task->tState = STATE_CREATE_SPRITES_AND_UI;
        break;
    }

    case STATE_CREATE_SPRITES_AND_UI:
    {
        // Real per-species vertical positioning (GetBattlerSpriteFinal_Y in
        // battle_anim_mons.c): base Y + this species' own front-pic y_offset (different
        // Pokemon have different sprite heights/centering) - its ground elevation.
        u16 coordSpecies = (milestone->species >= NUM_SPECIES) ? 0 : milestone->species; // >= : NUM_SPECIES is one past the last valid index
        s16 monY = MILESTONE_MON_BASE_Y + gMonFrontPicCoords[coordSpecies].y_offset - gEnemyMonElevation[coordSpecies];

        // The mon (slot 0) and trainer (slot 1) sprites below get their OBJ palettes written
        // directly to fixed slots, matching how real battle assigns battler palette slots. Real
        // battle protects those direct-written slots from its own tag-based sprite-palette
        // allocator by setting gReservedSpritePaletteCount = 4 (battle_main.c) before loading
        // anything tag-based (healthbox/ball/particle gfx below all go through that allocator) —
        // without this, the tag allocator scans from slot 0 and freely overwrites whatever's
        // sitting in slots 0/1, which is exactly what corrupted the mon/trainer/healthbox colors.
        gReservedSpritePaletteCount = 2;

        // Sentinel until STATE_THROW_BALL actually creates it (avoids destroying slot 0 if skipped early).
        task->tBallSpriteId = MAX_SPRITES;

        task->tMonSpriteId = CreateMonPicSprite(
            milestone->species,
            milestone->otId,
            milestone->personality,
            TRUE, // front pic
            MILESTONE_MON_BASE_X, monY,
            0, TAG_NONE,
            TRUE); // ignoreDeoxys

        // gSaveBlock2Ptr->playerGender (MALE=0/FEMALE=1) doubles as the trainer-pic table
        // index, same convention reshow_battle_screen.c uses for the real battle's player
        // sprite. SetMultiuseSpriteTemplateToTrainerBack (the same function
        // reshow_battle_screen.c's BATTLE_TYPE_STARTER handling uses) supplies the correct,
        // proven graphics/anims (gTrainerBackPicTable_Red/Leaf — plain ROM data, no runtime
        // decompression needed). Its own OAM template (gOamData_BattlerPlayer) is affine
        // (rotation/scale), which needs an affine matrix slot real battle allocates as part of
        // its own init that this standalone scene doesn't have — so the OAM/affineAnims get
        // overridden to a plain non-affine config afterward; the sprite doesn't need
        // battle-style zoom animation here anyway.
        LoadCompressedPalette(gTrainerBackPicPaletteTable[gSaveBlock2Ptr->playerGender].data, OBJ_PLTT_ID(1), PLTT_SIZE_4BPP);
        SetMultiuseSpriteTemplateToTrainerBack(gSaveBlock2Ptr->playerGender, B_POSITION_PLAYER_LEFT);
        gMultiuseSpriteTemplate.paletteTag = TAG_NONE;
        gMultiuseSpriteTemplate.oam = &sOamData_TrainerNonAffine;
        gMultiuseSpriteTemplate.affineAnims = gDummySpriteAffineAnimTable;
        task->tTrainerSpriteId = CreateSprite(&gMultiuseSpriteTemplate, MILESTONE_TRAINER_X, MILESTONE_TRAINER_Y, 0);
        gSprites[task->tTrainerSpriteId].oam.paletteNum = 1;
        // The template's own callback (SpriteCB_AllyMon) is real-battle-specific — it drives
        // the "slide into battle position" entrance animation using battle position globals
        // this standalone scene never sets up, so left alone it slides indefinitely toward a
        // garbage target. reshow_battle_screen.c's own CreateBattlerSprite does the exact same
        // override right after creating any battler sprite.
        gSprites[task->tTrainerSpriteId].callback = SpriteCallbackDummy;

        // BG_MILESTONE_TERRAIN's own graphic doesn't extend into WIN_MILESTONE_TEXT's screen
        // area (real battle terrain art never needs to -- the message box always covers it from
        // the very start of a real battle), so without this that whole strip would show raw
        // black backdrop for as long as the real bordered box + text is deferred below. A plain
        // fill in the same color as the header bar above (color 15, same as
        // DrawMilestoneQuestLogHeader's own FillWindowPixelRect call) reads as a natural
        // continuation of that bar instead. ShowMilestoneRecapText overwrites this with the real
        // bordered box graphic once the timed reveal below fires.
        FillWindowPixelBuffer(WIN_MILESTONE_TEXT, PIXEL_FILL(15));
        PutWindowTilemap(WIN_MILESTONE_TEXT);
        CopyWindowToVram(WIN_MILESTONE_TEXT, COPYWIN_FULL);

        // Real healthbox, built the same way reshow_battle_screen.c initializes one at battle
        // start: allocate the battle-sprite-data/gfx buffers UpdateHealthboxAttribute's HP-bar
        // path needs, load the real healthbox/healthbar sheets+palettes, then create/position/
        // populate/reveal the healthbox sprite for the opponent slot. gBattlerPositions[0] is
        // set too (left at the default player slot) only because BattleLoadAllHealthBoxesGfxAtOnce
        // unconditionally loads sheets for both battler indexes 0 and 1 in a singles layout.
        //
        // Reset stale battle flags so a leftover double-battle flag doesn't misdraw the healthbox.
        gBattleTypeFlags = 0;
        AllocateBattleSpritesData();
        AllocateMonSpritesGfx();
        gBattlerPositions[0] = B_POSITION_PLAYER_LEFT;
        gBattlerPositions[1] = MILESTONE_BATTLER_ID;
        BattleLoadAllHealthBoxesGfxAtOnce();
        {
            // Built directly into gEnemyParty[0] (with gBattlerPartyIndexes[MILESTONE_BATTLER_ID]
            // pointed at it), not a local struct Pokemon — some UpdateHealthboxAttribute
            // sub-helpers (UpdateStatusIconInHealthbox in particular) don't use the `mon` argument
            // at all and instead re-read &gEnemyParty[gBattlerPartyIndexes[battlerId]] directly,
            // which would otherwise render leftover state from whatever real battle last ran.
            struct Pokemon *tempMon = &gEnemyParty[0];

            gBattlerPartyIndexes[MILESTONE_BATTLER_ID] = 0;
            CreateMon(tempMon, milestone->species, milestone->level, 0, TRUE, milestone->personality, OT_ID_PRESET, milestone->otId);
            SetMonData(tempMon, MON_DATA_NICKNAME, milestone->nickname);
            SetMonData(tempMon, MON_DATA_HP, &milestone->opponentHP);
            SetMonData(tempMon, MON_DATA_MAX_HP, &milestone->opponentMaxHP);

            task->tHealthboxSpriteId = CreateBattlerHealthboxSprites(MILESTONE_BATTLER_ID);
            gHealthboxSpriteIds[MILESTONE_BATTLER_ID] = task->tHealthboxSpriteId;
            InitBattlerHealthboxCoords(MILESTONE_BATTLER_ID);
            SetHealthboxSpriteVisible(task->tHealthboxSpriteId);
            UpdateHealthboxAttribute(task->tHealthboxSpriteId, tempMon, HEALTHBOX_ALL);
        }

        if (task->tPlaybackMode)
            DrawMilestoneQuestLogHeader(task->tRemainingCount);

        // Quest log recap playback doesn't tint palettes automatically — fieldmap.c's tileset
        // loaders opt into it explicitly — see ApplyQuestLogTintIfNeeded's own comment. Every
        // palette this scene uses on entry (textbox, terrain, mon, trainer, healthbox/healthbar,
        // and the header bar above) has been loaded by this point.
        ApplyQuestLogTintIfNeeded();

        SetVBlankCallback(VBlankCB_QuestLogMilestoneScene);
        BeginNormalPaletteFade(PALETTES_ALL, 0, 16, 0, RGB_BLACK);
        task->tState = STATE_WAIT_FADE_IN;
        break;
    }

    case STATE_WAIT_FADE_IN:
        if (!gPaletteFade.active)
        {
            task->tTimer = 30;
            task->tTextRevealTimer = 30; // ~0.5s at 60fps
            task->tState = STATE_THROW_BALL;
        }
        break;

    case STATE_THROW_BALL:
        if (task->tTimer != 0)
        {
            task->tTimer--;
            break;
        }
        // Hand-scripted arc throw, built from the same generic primitives pokeball.c's own
        // outside-battle ball sprite code uses (InitAnimArcTranslation/TranslateAnimHorizontalArc)
        // — NOT the real AnimTask_ThrowBall*/SpriteCB_BallThrow chains, which read
        // gBattleSpritesDataPtr->animationData and gBattlerSpriteIds mid-sequence and would need
        // those faked out just to avoid crashing.
        // milestone->ballId -- the actual ball item used to catch this mon (ItemIdToBallId of the
        // caught mon's own MON_DATA_POKEBALL, captured in CaptureLatestBattleMilestoneData,
        // quest_log_battle.c) -- NOT always BALL_POKE. Confirmed live: catching with an Ultra Ball
        // still showed a plain Poke Ball in this recap before this field existed.
        LoadBallGfx(GetMilestoneBallId(milestone));
        ApplyQuestLogTintIfNeeded();
        // Real AnimTask_ThrowBallSpecial (battle_anim_special.c) creates the ball offset from the
        // player battler position by (-17, +11) for a male trainer / (-17, +13) for female — the
        // ball sits near the trainer during the windup, well before it's actually released.
        // MILESTONE_TRAINER_X/Y here is this scene's own equivalent of the real single-battle
        // B_POSITION_PLAYER_LEFT coordinate, so the same offset is applied to it directly.
        task->tBallSpriteId = CreateSprite(&gBallSpriteTemplates[GetMilestoneBallId(milestone)],
            MILESTONE_TRAINER_X - 17,
            MILESTONE_TRAINER_Y + (gSaveBlock2Ptr->playerGender == FEMALE ? 13 : 11),
            0);
        // Priority 1, not 0 -- at equal OAM priority, sprites always render in front of a BG
        // layer (a fixed GBA hardware rule), and BG_MILESTONE_TEXT (the header bar included) is
        // priority 0. The ball's own arc peak passes close enough to the top of the screen that
        // at priority 0 it visibly covered the "Previously on your quest" bar mid-flight.
        // Matches AnimateBallOpenParticles' own particle priority below (already 1, already
        // correctly behind the header) rather than inventing a different value.
        gSprites[task->tBallSpriteId].oam.priority = 1;
        // gBallSpriteTemplates[...]'s own .callback is SpriteCB_BallThrow — confirmed dead
        // code, since every real caller in pokeball.c overwrites sprite->callback before the
        // sprite ever ticks. This is the first caller that DIDN'T, so it was running every frame
        // via AnimateSprites() in parallel with the TranslateAnimHorizontalArc call below, then
        // (once it independently saw the arc finish) reading sprite->oam.affineParam as a bogus
        // task ID and cascading into gSprites[gBattlerSpriteIds[garbage battler]] — corrupting an
        // unrelated sprite slot indefinitely. That was the real cause of the endless slide.
        gSprites[task->tBallSpriteId].callback = SpriteCallbackDummy;

        // The player's own throw-arm animation, via the exact same public function real battle
        // uses for this at the equivalent moment in AnimTask_ThrowBallSpecial — the live
        // ball-throw-at-a-wild-mon task, distinct from the dead SpriteCB_BallThrow chain mentioned
        // above (that one only concerns the ball sprite itself). SpriteCB_PlayerThrowInit is
        // self-contained (just StartSpriteAnim + a callback handoff) and fully drives itself from
        // here via the trainer sprite's own callback chain, already ticking every frame through
        // AnimateSprites() in CB2_QuestLogMilestoneSceneMain.
        SpriteCB_PlayerThrowInit(&gSprites[task->tTrainerSpriteId]);

        task->tState = STATE_WAIT_BALL_RELEASE;
        break;

    // Real AnimTask_ThrowBallSpecial_PlaySfx has two branches. The (-5,-5)/(75,4) two-stage
    // reposition-and-hide dance only happens under BATTLE_TYPE_OLD_MAN_TUTORIAL — the tutorial
    // battle's own throw style (gentle underhand, ball hidden mid-throw). A normal player-vs-
    // wild-mon catch (the "else" branch) does none of that: the ball just sits at its spawn spot
    // from STATE_THROW_BALL and launches, unmoved, once animCmdIndex reaches 1 (not 2) — the
    // second distinct pose, right after the ~20-frame windup hold.
    case STATE_WAIT_BALL_RELEASE:
        if (gSprites[task->tTrainerSpriteId].animCmdIndex >= 1)
        {
            gSprites[task->tBallSpriteId].sTransl_Speed = 34;
            // Real battle's own ball-throw target is GetBattlerSpriteCoord(battler, BATTLER_COORD_Y)
            // - 16 — the RAW sBattlerCoords base Y (40 for the single-battle opponent slot), not
            // the elevation-adjusted GetBattlerSpriteCoord(battler, BATTLER_COORD_Y_PIC_OFFSET)
            // value gSprites[tMonSpriteId].y holds (that one factors in
            // gMonFrontPicCoords[].y_offset and gEnemyMonElevation[] per species). Using the
            // elevation-adjusted Y here made the ball's start-of-fall point — and so its final
            // landing spot, 40px further down — sit noticeably lower than real battle's for any
            // species with a nonzero elevation/y_offset delta.
            gSprites[task->tBallSpriteId].sTransl_DestX = gSprites[task->tMonSpriteId].x;
            gSprites[task->tBallSpriteId].sTransl_DestY = MILESTONE_MON_BASE_Y - 16;
            gSprites[task->tBallSpriteId].sTransl_ArcAmpl = -40;
            InitAnimArcTranslation(&gSprites[task->tBallSpriteId]);

            task->tState = STATE_BALL_ARC;
        }
        break;

    case STATE_BALL_ARC:
        if (TranslateAnimHorizontalArc(&gSprites[task->tBallSpriteId]))
        {
            struct Sprite *ball = &gSprites[task->tBallSpriteId];

            ball->x += ball->x2;
            ball->y += ball->y2;
            ball->x2 = 0;
            ball->y2 = 0;

            // AnimateBallOpenParticles plays SE_BALL_OPEN itself with no way to opt out short of
            // reimplementing the whole particle-burst effect by hand — stopped immediately after
            // via m4aSongNumStop so this scene stays silent as intended. LaunchBallFadeMonTask(FALSE, ...)
            // is the one-way "fade toward ball color, then stay" direction (mirrors the dead
            // SpriteCB_BallThrow/live SpriteCB_ThrowBall_ArcFlight precedent). selectedPalettes is
            // 0 here, NOT the "14" those callers pass — 14 is a bitmask (bits 0-15 = BG palette
            // slots, bits 16-31 = OBJ), and bits 1-3 happen to be blank/unused BG layers in a real
            // battle's own BG palette layout. In this scene those exact slots hold our visible
            // textbox (slots 0-1) and terrain (slots 2-4) palettes, so passing 14 through
            // BeginNormalPaletteFade whited those out instead of anything battle-related. The
            // mon's own OBJ-palette flash-to-ball-color still happens regardless, via the
            // unconditional BlendPalette(OBJ_PLTT_ID(battler), ...) call inside this same function.
            sMilestoneParticleTaskId = AnimateBallOpenParticles(ball->x, ball->y - 5, 1, 28, GetMilestoneBallId(milestone));
            m4aSongNumStop(SE_BALL_OPEN);
            ApplyQuestLogTintIfNeeded(); // AnimateBallOpenParticles loads its own particle palette

            // LaunchBallFadeMonTask blends the mon's OBJ palette toward sBallOpenFadeColors[ballId]
            // (battle_anim_special.c) frame by frame via BlendPalette, which writes straight into
            // gPlttBufferFaded from a hardcoded, always-vivid target color — bypassing
            // gPlttBufferUnfaded (and so this scene's own tinting) entirely. That table is static
            // to its own file with no way to substitute a grayscale/sepia-appropriate color, so
            // rather than have the mon flash a vivid color mid-recap, the flash is skipped
            // entirely when tinted — the shrink-and-fade sequence right after still reads clearly
            // as "caught" on its own.
            if (gGlobalFieldTintMode == QL_TINT_NONE)
                sMilestoneFadeTaskId = LaunchBallFadeMonTask(FALSE, gSprites[task->tMonSpriteId].oam.paletteNum, 0, GetMilestoneBallId(milestone));
            // gBallSpriteTemplates[...]'s anim 0 (default) is the closed pose; anim 1 opens
            // the lid (matches the real StartSpriteAnim(sprite, 1) call at this exact point in the
            // dead SpriteCB_BallThrow/live SpriteCB_ThrowBall_ArcFlight precedent).
            StartSpriteAnim(ball, 1);

            task->tTimer = 0;
            task->tState = STATE_CATCH_PAUSE;
        }
        break;

    // A beat of the ball just sitting open with the mon still fully visible, before the shrink
    // starts — matches the real capture's own SpriteCB_ThrowBall_TenFrameDelay, the pause
    // between the ball opening and the mon actually beginning to shrink into it.
    case STATE_CATCH_PAUSE:
        task->tTimer++;
        if (task->tTimer >= 10)
        {
            // Shrink-into-the-ball effect, scaled directly via SetSpriteRotScale each frame
            // (STATE_CATCH_SHRINK below) rather than through the AFFINEANIMCMD table-driven
            // affine-anim engine (InitSpriteAffineAnim/StartSpriteAffineAnim) — that engine kept
            // getting stuck for this sprite (affineAnimEnded never set, matrix values running
            // away), and driving the scale by hand from a plain frame counter sidesteps needing
            // to fully diagnose why. affineMode is DOUBLE (matching PrepareBattlerSpriteForRotScale's
            // own choice for battle-sized 64x64 sprites — NORMAL's bounding box doesn't grow with
            // the sprite during rotscale, and can clip/wrap at the OAM coordinate boundary).
            u8 matrixNum = AllocOamMatrix();
            if (matrixNum != 0xFF)
            {
                gSprites[task->tMonSpriteId].oam.matrixNum = matrixNum;
                gSprites[task->tMonSpriteId].oam.affineMode = ST_OAM_AFFINE_DOUBLE;
                CalcCenterToCornerVec(&gSprites[task->tMonSpriteId], gSprites[task->tMonSpriteId].oam.shape,
                    gSprites[task->tMonSpriteId].oam.size, ST_OAM_AFFINE_DOUBLE);
                SetSpriteRotScale(task->tMonSpriteId, 0x100, 0x100, 0);
            }

            // Real SpriteCB_ThrowBall_ShrinkMon (case 0) also pulls the mon toward the ball's
            // exact position over the same 28 frames, via a per-frame Q8.8 delta computed once
            // here from the vertical gap between them: gMonShrinkDelta = distance * 256 / 28.
            // Reimplemented with signed math (real uses u16/u32) since this scene's mon can sit
            // above OR below the ball depending on species elevation, unlike a real battle's
            // fixed battler slots.
            {
                s32 distance = gSprites[task->tMonSpriteId].y - gSprites[task->tBallSpriteId].y;
                task->tShrinkDelta = (distance * 256) / 28;
            }

            task->tTimer = 0;
            task->tState = STATE_CATCH_SHRINK;
        }
        break;

    // Matches real battle's own timing exactly: SpriteCB_ThrowBall_ShrinkMon ramps
    // SetSpriteRotScale from 0x100 to 0x480 in steps of 0x20 — (0x480-0x100)/0x20 = 28 frames
    // (the same 28 stored in the real gMonShrinkDuration global).
    case STATE_CATCH_SHRINK:
        task->tTimer++;
        gSprites[task->tMonSpriteId].y2 = -((task->tTimer * task->tShrinkDelta) >> 8);
        if (task->tTimer >= 28)
        {
            struct Sprite *ball = &gSprites[task->tBallSpriteId];

            gSprites[task->tMonSpriteId].invisible = TRUE;
            if (gSprites[task->tMonSpriteId].oam.affineMode != ST_OAM_AFFINE_OFF)
                FreeOamMatrix(gSprites[task->tMonSpriteId].oam.matrixNum);
            gSprites[task->tMonSpriteId].oam.affineMode = ST_OAM_AFFINE_OFF;

            // Anim 2 closes the lid back over the caught mon (frame 4 -> frame 0, the reverse of
            // anim 1's open sequence).
            StartSpriteAnim(ball, 2);

            // One-time transition into the fall+bounce sequence below: the same instant
            // "drop to the ground" position jump and bounce-decay math as the real capture's
            // SpriteCB_ThrowBall_InitialFall/SpriteCB_ThrowBall_Bounce (battle_anim_special.c),
            // reimplemented rather than called directly (those are static, and branch into the
            // shake-and-click phase via gBattleSpritesDataPtr at their very end, which this
            // standalone scene skips entirely in favor of just moving on to the recap text).
            // Real battle's own amplitude: 40, decaying by 10/bounce, landing exactly on 0 after
            // 4 bounces. Used verbatim — this scene loads the same terrain graphic at the same
            // scroll position real battle does, and the mon sits at the real single-battle
            // opponent coordinates, so the vertical scale here matches real battle exactly.
            ball->y += Cos(0, 40);
            // STATE_CATCH_BOUNCE's own case 0 doesn't set this until its first tick, one frame
            // from now -- without it, this exact frame renders at the full y += Cos(0, 40)
            // landing position (y2 still 0 from before), then next frame's y2 = -Cos(0, 40) snaps
            // it right back up before the bounce sweep actually starts, a one-frame "teleport to
            // the ground and back" glitch. Setting the same value here keeps the rendered position
            // (y + y2) continuous across the state transition.
            ball->y2 = -Cos(0, 40);
            ball->data[3] = 0;
            ball->data[4] = 40;
            ball->data[5] = 0;

            task->tState = STATE_CATCH_BOUNCE;
        }
        else
        {
            s16 scale = 0x100 + task->tTimer * 0x20;
            SetSpriteRotScale(task->tMonSpriteId, scale, scale, 0);
        }
        break;

    case STATE_CATCH_BOUNCE:
    {
        struct Sprite *ball = &gSprites[task->tBallSpriteId];
        bool8 lastBounce = FALSE;

        switch (ball->data[3] & 0xFF)
        {
        case 0: // settling toward ground contact (quarter-cosine sweep 0 -> 64)
            ball->y2 = -Cos(ball->data[5], ball->data[4]);
            ball->data[5] += (ball->data[3] >> 8) + 4;
            if (ball->data[5] >= 64)
            {
                ball->data[4] -= 10; // each bounce is lower than the last
                ball->data[3] += 257; // bumps the bounce counter, switches to the rebound phase
                if ((ball->data[3] >> 8) == 4)
                    lastBounce = TRUE;
            }
            break;
        case 1: // rebounding back up (quarter-cosine sweep 64 -> 0), then repeats case 0
            ball->y2 = -Cos(ball->data[5], ball->data[4]);
            ball->data[5] -= (ball->data[3] >> 8) + 4;
            if (ball->data[5] <= 0)
            {
                ball->data[5] = 0;
                ball->data[3] &= ~0xFF; // back to settling, for the next (smaller) bounce
            }
            break;
        }

        if (lastBounce)
        {
            ball->y2 = 0;
            task->tState = STATE_SHOW_TEXT;
        }
        break;
    }

    // Safety net only -- by this point in the sequence the timed reveal above has almost always
    // already shown the text well earlier (it fires ~0.5s after fade-in, long before the
    // throw/catch animation finishes). Only actually does anything if that somehow didn't fire.
    case STATE_SHOW_TEXT:
        if (!task->tTextShown)
        {
            ShowMilestoneRecapText(milestone, def);
            task->tTextShown = TRUE;
        }
        task->tTimer = 120; // 2 seconds at 60fps -- auto-advance countdown starts once the ball
                             // finishes bouncing (this state is entered right after that)
        task->tState = STATE_WAIT_INPUT;
        break;

    // Advances automatically 2 seconds after the ball's bounce animation ends, same as the
    // normal quest log recap moving itself along -- a button press still skips ahead sooner.
    // Doesn't accept input or count down until the text is done printing (see
    // BSTATE_WAIT_INPUT's own identical comment above) -- not currently needed by this scene's
    // own short texts, but kept consistent with the battle scene's own fix.
    case STATE_WAIT_INPUT:
        if (IsTextPrinterActive(WIN_MILESTONE_TEXT))
            break;
        if (JOY_NEW(A_BUTTON | B_BUTTON) || --task->tTimer == 0)
        {
            // JOY_NEW(B_BUTTON) reads FALSE here if the auto-advance timer is what fired instead
            // of a button press, correctly treating that as a normal A-style advance.
            task->tAbortPlayback = JOY_NEW(B_BUTTON);
            BeginNormalPaletteFade(PALETTES_ALL, 0, 0, 16, RGB_BLACK);
            task->tState = STATE_FADE_OUT;
        }
        break;

    case STATE_FADE_OUT:
        task->tState = STATE_WAIT_FADE_OUT;
        break;

    case STATE_WAIT_FADE_OUT:
        if (!gPaletteFade.active)
            task->tState = STATE_CLEANUP;
        break;

    case STATE_CLEANUP:
    {
        bool8 playbackMode = task->tPlaybackMode;
        bool8 abortPlayback = task->tAbortPlayback;

        // Force down the ball-open helper tasks if a skip caught either mid-run.
        if (sMilestoneParticleTaskId != 0xFF)
        {
            DestroyTask(sMilestoneParticleTaskId);
            sMilestoneParticleTaskId = 0xFF;
        }
        if (sMilestoneFadeTaskId != 0xFF)
        {
            DestroyTask(sMilestoneFadeTaskId);
            sMilestoneFadeTaskId = 0xFF;
        }

        // Free the shrink-effect matrix if skipped before its own normal free point ran.
        if (gSprites[task->tMonSpriteId].oam.affineMode != ST_OAM_AFFINE_OFF)
            FreeOamMatrix(gSprites[task->tMonSpriteId].oam.matrixNum);
        FreeAndDestroyMonPicSprite(task->tMonSpriteId);
        // Created directly via CreateSprite (see STATE_CREATE_SPRITES_AND_UI), not through the
        // trainer_pokemon_sprites.c bookkeeping system, so it's freed the same generic way.
        DestroySprite(&gSprites[task->tTrainerSpriteId]);
        if (task->tBallSpriteId < MAX_SPRITES && gSprites[task->tBallSpriteId].inUse)
        {
            DestroySprite(&gSprites[task->tBallSpriteId]);
            FreeBallGfx(GetMilestoneBallId(milestone));
        }

        // Healthbox sprites plus the sheets/palettes BattleLoadAllHealthBoxesGfxAtOnce loaded for
        // both battler slots (it always loads both in a singles layout, even though only the
        // opponent slot's healthbox actually got created above) — these are tag-based VRAM tile/
        // palette allocations, not general heap memory, so leaving them "in use" would exhaust
        // that pool a little more each time this scene runs.
        DestoryHealthboxSprite(task->tHealthboxSpriteId);
        FreeSpriteTilesByTag(TAG_HEALTHBOX_PLAYER1_TILE);
        FreeSpriteTilesByTag(TAG_HEALTHBOX_OPPONENT1_TILE);
        FreeSpriteTilesByTag(TAG_HEALTHBAR_PLAYER1_TILE);
        FreeSpriteTilesByTag(TAG_HEALTHBAR_OPPONENT1_TILE);
        FreeSpritePaletteByTag(TAG_HEALTHBOX_PAL);
        FreeSpritePaletteByTag(TAG_HEALTHBAR_PAL);
        FreeBattleSpritesData();
        FreeMonSpritesGfx();
        gReservedSpritePaletteCount = 0;

        FreeAllWindowBuffers();
        DestroyTask(taskId);

        // Live popup from a map script (TriggerQuestLogMilestone) returns to the field script
        // that launched it. One step in an ongoing Continue recap (LaunchQuestLogMilestoneForPlayback)
        // instead advances the recap's own merged playhead (A) or abandons the rest of it
        // entirely (B) — QuestLog_AdvancePlayhead_/QuestLog_AbortPlayback_ (quest_log.h), matching
        // QL_HandleInput's own A-vs-B distinction for normal scenes exactly.
        if (playbackMode)
        {
            if (abortPlayback)
                QuestLog_AbortPlayback_();
            else
                QuestLog_AdvancePlayhead_();
        }
        else
        {
            SetMainCallback2(CB2_ReturnToFieldContinueScript);
        }
        break;
    }
    }
}

// ---------------------------------------------------------------------------------------------
// MILESTONE_TYPE_BATTLE: a two-sided recreation of the player's own Pokemon delivering the
// finishing blow that faints an opponent's, using the real single-battle sprite/healthbox
// pipeline for BOTH sides (unlike the one-sided catch scene above, which only ever creates an
// opponent-side healthbox). A separate task function from Task_QuestLogMilestoneScene, per the
// approved plan — this shares the BG/window/tint/header setup above, but nothing about the
// catch-specific ball-throw state machine, so nothing here can regress the already-tested catch
// scene.

enum
{
    BSTATE_INIT_SCREEN,
    BSTATE_LOAD_GFX,
    BSTATE_CREATE_SPRITES_AND_UI,
    BSTATE_WAIT_FADE_IN,
    BSTATE_ATTACK_START,
    BSTATE_ATTACK_WAIT,
    BSTATE_ATTACK_FLASH_FALLBACK,
    BSTATE_ATTACK_PAUSE,
    BSTATE_HP_DRAIN_START,
    BSTATE_HP_DRAIN_WAIT,
    // wasCaught == FALSE:
    BSTATE_FAINT_PAUSE,
    BSTATE_FAINT_START,
    BSTATE_FAINT_WAIT,
    // wasCaught == TRUE -- see BSTATE_HP_DRAIN_WAIT's own branch. Same shape as the catch scene's
    // own STATE_THROW_BALL..STATE_CATCH_BOUNCE above, adapted for the battle scene's own sprites.
    BSTATE_THROW_BALL,
    BSTATE_WAIT_BALL_RELEASE,
    BSTATE_BALL_ARC,
    BSTATE_CATCH_PAUSE,
    BSTATE_CATCH_SHRINK,
    BSTATE_CATCH_BOUNCE,
    BSTATE_SHOW_TEXT,
    BSTATE_WAIT_INPUT,
    BSTATE_FADE_OUT,
    BSTATE_WAIT_FADE_OUT,
    BSTATE_CLEANUP,
};

// Free task data slots -- data[0]/[1]/[4]/[8]/[9] (tState/tTimer/tMilestoneId/tPlaybackMode/
// tRemainingCount) already mean the same thing here as in the catch scene above and are reused
// as-is; these four are new, battle-scene-only fields.
#define tOpponentSpriteId    data[10]
#define tPlayerSpriteId      data[11]
#define tOpponentHealthboxId data[12]
#define tPlayerHealthboxId   data[13]
#define tBattleTrainerSpriteId data[14] // separate name from the catch scene's own tTrainerSpriteId (data[3]) above -- same file, same macro namespace
#define tPlayerMonMatrixNum   data[15] // OAM affine matrix slot for MILESTONE_ALLY_MON_SCALE, 0xFF if none allocated
#define tBattleAbortPlayback  data[2] // TRUE if B (not A) was pressed to skip -- see BSTATE_CLEANUP; separate name/slot from the catch scene's own tAbortPlayback (data[12]) above
#define tBattleBallSpriteId   data[3] // only used on the wasCaught path (BSTATE_THROW_BALL onward); separate name/slot from the catch scene's own tBallSpriteId (data[5]) above
#define tBattleShrinkDelta    data[5] // ditto, separate from the catch scene's own tShrinkDelta (data[6])
#define tBattleTextRevealTimer data[6] // counts down to the timed textbox reveal, independent of tState; separate slot from the catch scene's own tTextRevealTimer (data[10]) above
#define tBattleTextShown       data[7] // guards against showing the recap text a second time; separate slot from the catch scene's own tTextShown (data[11]) above

// Real single-battle double-battle spacing (sBattlerCoords[double battle][B_POSITION_PLAYER_LEFT],
// battle_anim_mons.c) borrowed for the trainer's own spot, standing just behind and to the side of
// their own mon (which stays at its real single-battle position, unmoved) rather than an arbitrary
// guess -- close enough together to read as "together," far enough apart not to fully overlap.
#define MILESTONE_BATTLE_TRAINER_X 32
#define MILESTONE_BATTLE_TRAINER_Y 80

// Same borrowed-double-battle-spacing technique as the ally trainer's own X/Y above, mirrored for
// the opponent's side: sBattlerCoords[double battle][B_POSITION_OPPONENT_RIGHT] (battle_anim_mons.c)
// -- the double-battle partner slot standing just behind and to the side of the single-battle
// opponent position (176, 40) this scene's own opponent mon sprite actually uses.
#define MILESTONE_BATTLE_OPPONENT_TRAINER_X 200
#define MILESTONE_BATTLE_OPPONENT_TRAINER_Y 32

// Affine scale for the ally mon sprite, for playing with perspective (e.g. shrinking it down to
// read as "standing further back"). 0x100 = real, unscaled size (same units the catch scene's own
// STATE_CATCH_SHRINK effect uses) -- LARGER values shrink it, SMALLER values enlarge it, same
// inverse relationship real affine hardware scaling always has. Set to 0x100 to leave it off
// entirely (no OAM matrix gets allocated for it in that case).
#define MILESTONE_ALLY_MON_SCALE 0x175

// MOVE_TACKLE's animation script uses monbg/clearmonbg (data/battle_anim_scripts.s), which
// temporarily converts a battler sprite's pixels into background tile data on real battle's own
// BG1/BG2 scratch slots (charBaseIndex 1) for effects like the "duck behind the scenery" lunge
// look. Its tile write always lands exactly one charblock past that -- charblock 2 -- REGARDLESS
// of which move or scene calls it; this is baked into real battle's own GetBattleAnimBg1Data/
// GetBattleAnimBgData, not something a caller controls. Confirmed by live testing and address
// tracing through several rounds: this only stays harmless in a real battle because real terrain
// graphics are apparently authored to leave their own first ~128 tiles of that block blank
// (charblock 2 doubles as terrain's own primary block, hardware slot BG3), AND because charblock
// 3 is left completely free beside it as terrain's own separate overflow margin. This scene has
// exactly 4 addressable BG charblocks total (0-3) and needs block 0 (text) and block 2 (terrain,
// whose real compressed asset assumes that exact charBaseIndex) fixed -- leaving no charblock
// where the scratch BGs could sit whose own +1 overflow doesn't land on one of those two, and at
// least one real terrain graphic in this project (BATTLE_TERRAIN_PLAIN) does NOT leave charblock
// 2's first tiles blank the way real battle's own terrain assets apparently do, so the "real
// battle relies on this being safe" assumption doesn't hold here. No move is vetted as safe under
// this VRAM budget; every finishing move uses the flash + SE fallback below instead.
static bool8 IsMilestoneMoveAnimSafe(u16 move)
{
    return FALSE;
}

// BattleLoadPlayerMonSpriteGfx/BattleLoadOpponentMonSpriteGfx, IsBattlerSpritePresent (gates
// whether DoMoveAnim's ANIM_ATTACKER/ANIM_TARGET sprites resolve at all), and several other real
// battle-anim helpers all read the player-side mon straight out of gPlayerParty[gBattlerPartyIndexes[0]]
// internally, bypassing whatever "mon" pointer gets passed around explicitly -- unlike the
// opponent side's gEnemyParty[0] (an established always-safe-outside-battle scratch slot, e.g.
// already used by trades/Day Care), gPlayerParty IS the live runtime party the rest of the
// overworld (party menu, follower Pokemon, script commands) reads directly the moment this
// scene's own CB2 hands control back. So slot 0 gets backed up here and restored in
// BSTATE_CLEANUP instead of being freely overwritten -- safe specifically because this scene
// fully owns the screen (its own CB2/VBlank) for its entire duration, so nothing else can ever
// observe the temporary swap in between.
static EWRAM_DATA struct Pokemon sBattleMilestoneBackupPlayerMon = {};

// Opponent trainer sprite ID for a trainer-battle recreation (milestone->trainerId != TRAINER_NONE)
// -- MAX_SPRITES sentinel when not in use (no trainer battle this run, or not created yet), same
// convention BSTATE_CREATE_SPRITES_AND_UI's own tBattleBallSpriteId sentinel uses. Kept as a
// static rather than a task data slot: all 16 task data slots (data[0]-data[15]) are already used
// above, and this scene only ever runs as a single instance, so a static works exactly like an
// extra task data slot would -- same reasoning as sBattleMilestoneBackupPlayerMon just above.
static EWRAM_DATA u8 sBattleMilestoneOpponentTrainerSpriteId = MAX_SPRITES;

// Stand-in QuestLogMilestoneDef for a scene-sourced battle scene (QL_MILESTONE_SOURCE_SCENE) --
// a battle-type normal quest log scene has no curated def of its own. .mapId/.text are unused
// (ShowBattleMilestoneRecapText checks for this exact def by pointer identity and takes a
// completely separate text path for it, see below); .battleTerrain still matters (the scene's
// own terrain load) so it gets a real, generic value.
static const struct QuestLogMilestoneDef sWildBattleSceneDef =
{
    .mapId = 0,
    .text = NULL,
    .type = MILESTONE_TYPE_BATTLE,
    .battleTerrain = BATTLE_TERRAIN_PLAIN,
};

static void ShowBattleMilestoneRecapText(struct QuestLogMilestone *milestone, const struct QuestLogMilestoneDef *def)
{
    // Scene-sourced (a wild encounter, not a curated milestone) -- original vanilla wording
    // instead of the milestone system's own shorter default text, including the location clause
    // (gText_QuestLog_CaughtWildMon/_DefeatedWildMon, quest_log.h, used the same GetMapNameGeneric
    // lookup). Identified by def's own identity rather than a separate parameter, since
    // Task_QuestLogBattleMilestoneScene already resolves def to this exact pointer for that case.
    if (def == &sWildBattleSceneDef)
    {
        StringCopy(gStringVar1, milestone->playerNickname);
        StringCopy(gStringVar2, milestone->nickname);
        GetMapNameGeneric(gStringVar3, milestone->mapSec);
        StringExpandPlaceholders(gStringVar4, milestone->wasCaught ? gText_QuestLogMilestone_CaughtWildMon : gText_QuestLogMilestone_DefeatedWildMon);
        DrawMilestoneRecapTextbox(gStringVar4);
        return;
    }

    // Each piece is a plain StringCopy into its own STR_VAR (no concatenation, no overflow risk).
    if (milestone->wasCaught)
    {
        // Only a rogue-mon battle can end in a catch, so this text is shared, not per-def.
        StringCopy(gStringVar1, milestone->playerNickname);
        StringCopy(gStringVar2, milestone->nickname);
        StringExpandPlaceholders(gStringVar4, gText_QuestLogMilestone_RogueBattleCatch);
    }
    else
    {
        StringCopy(gStringVar1, (milestone->trainerId < NUM_TRAINERS) ? gTrainers[milestone->trainerId].trainerName : gTrainers[TRAINER_NONE].trainerName);
        StringCopy(gStringVar2, milestone->nickname);
        if (milestone->causeType == MILESTONE_CAUSE_MOVE)
            StringCopy(gStringVar3, (milestone->finishingMove < MOVES_COUNT) ? gMoveNames[milestone->finishingMove] : gMoveNames[MOVE_NONE]);
        else
            StringCopy(gStringVar3, gText_QuestLogMilestone_PassiveCause);
        StringExpandPlaceholders(gStringVar4, def->text);
    }
    DrawMilestoneRecapTextbox(gStringVar4);
}

static void Task_QuestLogBattleMilestoneScene(u8 taskId)
{
    struct Task *task = &gTasks[taskId];
    // High byte of tMilestoneId carries QL_MILESTONE_SOURCE_ARRAY/_SCENE -- see that constant's
    // own comment (near sPendingMilestoneSource) for why. Everything past this point just uses
    // the resolved milestone/def pointers, so nothing else in this function needs to know which
    // source it came from.
    bool8 isSceneSource = (task->tMilestoneId >> 8) == QL_MILESTONE_SOURCE_SCENE;
    u8 realIndex = task->tMilestoneId & 0xFF;
    struct QuestLogMilestone *milestone = isSceneSource ? QL_GetSceneBattleSnapshot(realIndex) : GetMilestone(realIndex);
    const struct QuestLogMilestoneDef *def = isSceneSource ? &sWildBattleSceneDef : GetMilestoneDef(realIndex);

    // Reveals the textbox ~0.5s after the scene's own fade-in completes (tBattleTextRevealTimer
    // is armed in BSTATE_WAIT_FADE_IN below) rather than only at the very end of the attack/drain/
    // faint-or-catch sequence -- matches the starter-catch scene's own identical mechanism
    // (Task_QuestLogMilestoneScene, tTextRevealTimer, above).
    if (task->tBattleTextRevealTimer > 0)
    {
        if (--task->tBattleTextRevealTimer == 0)
        {
            ShowBattleMilestoneRecapText(milestone, def);
            task->tBattleTextShown = TRUE;
        }
    }

    // Matches normal quest log recap playback's own "press A/B to skip this scene" behavior
    // (QL_HandleInput, quest_log.c), and the starter-catch milestone's own equivalent -- only
    // during playback (a live, first-time unlock always plays in full), cutting straight to the
    // same fade-out BSTATE_WAIT_INPUT already uses instead of waiting through the rest of the
    // attack/drain/faint sequence. A and B aren't the same there, though: A skips just this scene
    // and moves to the next entry, while B abandons the rest of the whole recap and jumps
    // straight to the final "saved game" scene -- tBattleAbortPlayback records which one was
    // pressed so BSTATE_CLEANUP can call the matching QuestLog_AdvancePlayhead_/
    // QuestLog_AbortPlayback_. Shows the recap text first if the timed reveal above hasn't fired
    // yet, so skipping early never means missing what the milestone actually says.
    if (task->tPlaybackMode && task->tState >= BSTATE_WAIT_FADE_IN && task->tState < BSTATE_WAIT_INPUT
     && JOY_NEW(A_BUTTON | B_BUTTON))
    {
        if (!task->tBattleTextShown)
        {
            ShowBattleMilestoneRecapText(milestone, def);
            task->tBattleTextShown = TRUE;
        }
        task->tBattleAbortPlayback = JOY_NEW(B_BUTTON);
        BeginNormalPaletteFade(PALETTES_ALL, 0, 0, 16, RGB_BLACK);
        task->tState = BSTATE_FADE_OUT;
    }

    switch (task->tState)
    {
    case BSTATE_INIT_SCREEN:
        // Identical full screen takeover to Task_QuestLogMilestoneScene's own STATE_INIT_SCREEN
        // -- duplicated rather than shared, per the plan's own reasoning for a separate task
        // function in the first place.
        sMilestoneParticleTaskId = 0xFF;
        sMilestoneFadeTaskId = 0xFF;
        SetVBlankCallback(NULL);
        DmaClearLarge16(3, (void *)VRAM, VRAM_SIZE, 0x1000);
        DmaClear32(3, (void *)OAM, OAM_SIZE);
        DmaClear16(3, (void *)PLTT, PLTT_SIZE);
        SetGpuReg(REG_OFFSET_DISPCNT, 0);
        ResetBgsAndClearDma3BusyFlags(0);
        InitBgsFromTemplates(0, sMilestoneBgTemplates, ARRAY_COUNT(sMilestoneBgTemplates));
        ChangeBgX(BG_MILESTONE_TEXT, 0, BG_COORD_SET);
        ChangeBgY(BG_MILESTONE_TEXT, 0, BG_COORD_SET);
        ChangeBgX(BG_MILESTONE_TERRAIN, 0, BG_COORD_SET);
        ChangeBgY(BG_MILESTONE_TERRAIN, 0, BG_COORD_SET);
        InitWindows(sMilestoneWindowTemplates);
        DeactivateAllTextPrinters();
        SetGpuReg(REG_OFFSET_DISPCNT, DISPCNT_OBJ_1D_MAP | DISPCNT_OBJ_ON);
        ShowBg(BG_MILESTONE_TEXT);
        ShowBg(BG_MILESTONE_TERRAIN);
        // The two Cmd_monbg scratch BGs (hardware slots 1/2, see the enum comment above) are
        // deliberately never left shown -- but ShowBg is also the ONLY thing that ever pushes a
        // BG's charBase/mapBase/screenSize/priority from InitBgsFromTemplates' software shadow
        // into the real BGxCNT hardware register (confirmed via debug log: without this, real
        // BG1CNT/BG2CNT just keep whatever was left over from something else that ran on this
        // hardware before, since SetAnimBgAttribute's read-modify-write operates on the REAL
        // register, not the shadow). HideBg right after only clears the DISPCNT enable bit, not
        // that pushed BGxCNT value or the "visible" flag LoadBgVram itself checks -- so this
        // gives Cmd_monbg's writes a real, correctly-addressed, still-invisible destination.
        ShowBg(1);
        HideBg(1);
        ShowBg(2);
        HideBg(2);
        task->tState = BSTATE_LOAD_GFX;
        break;

    case BSTATE_LOAD_GFX:
    {
        const u32 *terrainTiles, *terrainMap, *terrainPal;

        LoadPalette(GetTextWindowPalette(4), BG_PLTT_ID(15), PLTT_SIZE_4BPP);

        GetBattleTerrainGfxPtrs(def->battleTerrain, &terrainTiles, &terrainMap, &terrainPal);
        LZDecompressVram(terrainTiles, (void *)BG_CHAR_ADDR(2));
        LZDecompressVram(terrainMap, (void *)BG_SCREEN_ADDR(26));
        LoadCompressedPalette(terrainPal, BG_PLTT_ID(2), 3 * PLTT_SIZE_4BPP);

        task->tState = BSTATE_CREATE_SPRITES_AND_UI;
        break;
    }

    case BSTATE_CREATE_SPRITES_AND_UI:
    {
        u8 posY;
        // Clamp stale/corrupted species before it hits CreateMon/SetMultiuseSpriteTemplateToPokemon.
        u16 species = (milestone->species >= NUM_SPECIES) ? SPECIES_NONE : milestone->species;
        u16 playerSpecies = (milestone->playerSpecies >= NUM_SPECIES) ? SPECIES_NONE : milestone->playerSpecies;

        // Sentinel until (and unless) BSTATE_THROW_BALL actually creates it -- lets BSTATE_CLEANUP
        // tell "wasCaught, but skipped before the ball sprite was ever allocated" apart from a
        // real, in-use sprite ID (which could otherwise land on slot 0 like any other sprite).
        task->tBattleBallSpriteId = MAX_SPRITES;

        // Real single-battle layout for both sides, driven by the real battle-position tables
        // (sBattlerCoords/GetBattlerSpriteFinal_Y via GetBattlerSpriteCoord) rather than a manual
        // replica -- correct for free once these globals are set up, matching what
        // reshow_battle_screen.c's own LoadBattlerSpriteGfx/CreateBattlerSprite/
        // CreateHealthboxSprite do for a real 1v1 battle.
        gBattleTypeFlags = 0; // guarantees IsDoubleBattle()/IS_DOUBLE_BATTLE() read FALSE below --
                               // several real-battle-anim helpers branch on double-battle partner
                               // battlers (2/3) that this scene never sets up.
        gBattlersCount = 2;
        gBattlerPositions[0] = B_POSITION_PLAYER_LEFT;
        gBattlerPositions[1] = MILESTONE_BATTLER_ID;
        // 0xFF is IsBattlerSpritePresent's own "no such battler" sentinel (battle_anim_mons.c).
        // Real battle always sets this for every unused battler slot in a non-double battle;
        // left as leftover EWRAM garbage here, some move-anim commands that probe a battler's
        // "flank partner" (BIT_FLANK-XOR'd battler index -- Cmd_monbg being one) could otherwise
        // find a stale, garbage-populated "battler 2/3" and act on whatever sprite ID happens to
        // be sitting in gBattlerSpriteIds[2]/[3].
        gBattlerPositions[2] = 0xFF;
        gBattlerPositions[3] = 0xFF;
        gBattlerPartyIndexes[0] = 0;
        gBattlerPartyIndexes[1] = 0;
        gBattleMonForms[0] = 0;
        gBattleMonForms[1] = 0;

        // 3, not 2 -- the trainer sprite below gets its own direct-written OBJ palette slot (2),
        // on top of the two battlers' own (0/1), and all three need protecting from the tag-based
        // sprite-palette allocator the same way the catch scene's own mon+trainer already are.
        gReservedSpritePaletteCount = 3;

        AllocateBattleSpritesData();
        AllocateMonSpritesGfx();
        BattleLoadAllHealthBoxesGfxAtOnce();

        // Found via debug log address tracing: Cmd_monbg's own tile write (CopyBattlerSpriteToBg,
        // via GetBattleAnimBg1Data/GetBattleAnimBgData's tilesOffset -- exactly one charblock's
        // worth of tiles) deliberately lands one charblock PAST the scratch BG's own
        // charBaseIndex (1) -- i.e. at charblock 2, now empty on purpose (see
        // BG_MILESTONE_TERRAIN's own enum comment above for why terrain moved out of it).
        // AllocateBattleResources (battle_util2.c) -- the ONLY thing that ever allocates
        // gBattleAnimBgTileBuffer/gBattleAnimBgTilemapBuffer and points BG1/BG2's own tilemap
        // buffers at them -- is never called by this standalone scene, so those pointers stayed
        // NULL: the write's source data (meant to be the mon's own valid converted pixels) was
        // actually garbage read from near address 0. Replicating just these two allocations (not
        // the rest of AllocateBattleResources, which does a lot more real-battle setup this scene
        // doesn't need) gives that write a valid source instead.
        gBattleAnimBgTileBuffer = AllocZeroed(0x2000);
        gBattleAnimBgTilemapBuffer = AllocZeroed(0x1000);
        SetBgTilemapBuffer(1, gBattleAnimBgTilemapBuffer);
        SetBgTilemapBuffer(2, gBattleAnimBgTilemapBuffer);

        // Opponent's own mon -- gEnemyParty[0] is the same always-safe-outside-battle scratch
        // slot the starter-catch scene above already uses. Drawn starting at opponentHP (the HP
        // right before the finishing hit, not full) rather than opponentMaxHP -- the health bar
        // below animates the rest of the way down to 0, recreating that specific hit landing.
        CreateMon(&gEnemyParty[0], species, milestone->level, 0, TRUE, milestone->personality, OT_ID_PRESET, milestone->otId);
        SetMonData(&gEnemyParty[0], MON_DATA_NICKNAME, milestone->nickname);
        SetMonData(&gEnemyParty[0], MON_DATA_HP, &milestone->opponentHP);
        SetMonData(&gEnemyParty[0], MON_DATA_MAX_HP, &milestone->opponentMaxHP);

        // Player's own mon -- see sBattleMilestoneBackupPlayerMon's own comment above for why
        // this one gets backed up/restored instead of just overwritten outright. Drawn at its
        // real ending HP (it never faints on a win, so this is accurate, not a guess).
        sBattleMilestoneBackupPlayerMon = gPlayerParty[0];
        CreateMon(&gPlayerParty[0], playerSpecies, milestone->playerLevel, 0, TRUE, milestone->playerPersonality, OT_ID_PRESET, milestone->playerOtId);
        SetMonData(&gPlayerParty[0], MON_DATA_NICKNAME, milestone->playerNickname);
        SetMonData(&gPlayerParty[0], MON_DATA_HP, &milestone->playerHP);
        SetMonData(&gPlayerParty[0], MON_DATA_MAX_HP, &milestone->playerMaxHP);
        // CreateMon above rolled fixedIV=0 -- i.e. all-zero IVs, not this mon's own real ones --
        // so the max HP CalculateMonStats is about to (re)compute below would otherwise be off by
        // however many HP those real IV/EV points are worth.
        SetMonData(&gPlayerParty[0], MON_DATA_HP_IV, &milestone->playerHpIV);
        SetMonData(&gPlayerParty[0], MON_DATA_HP_EV, &milestone->playerHpEV);
        // Right before the KO's own EXP gain, not post-battle -- CreateMon above would otherwise
        // default this to playerLevel's own exact exp floor (an empty-looking bar), same "moment
        // before the hit" snapshot playerHP already uses. UpdateHealthboxAttribute (below, via
        // HEALTHBOX_ALL) reads this to draw the EXP bar under the player's own healthbox.
        SetMonData(&gPlayerParty[0], MON_DATA_EXP, &milestone->playerExp);
        // If this exact KO's own EXP gain was what leveled the mon up, playerLevel/playerHP/
        // playerMaxHP (all captured post-battle, at the very end) describe one level ahead of
        // playerExp (captured right before that gain) -- MON_DATA_LEVEL is a separately cached
        // field (mon->level), NOT re-derived from EXP on every read, so without this it stays at
        // CreateMon's own playerLevel above while the EXP bar math further down reads
        // gExperienceTables at THAT (wrong, too-high) level's threshold, sending currExpBarValue
        // negative and drawing an empty-looking bar regardless of the real EXP value -- and the
        // healthbox would show a "Lv6" mon with a Lv7-sized max HP.
        // CalculateMonStats (pokemon.c) is the real engine's own level-up recalculation: it
        // re-derives the level from whatever EXP is currently set, recomputes max HP from that
        // level + this mon's own IVs/EVs, and adjusts current HP by the exact same delta a real
        // level-up would (currentHP += newMaxHP - oldMaxHP) -- i.e. it reverses playerHP/
        // playerMaxHP's own post-gain values back to what they'd have been right before this
        // exact KO's gain, using the same math the game uses to go the other way. Keeps level,
        // EXP, and both HP fields all on the same "moment before the hit" snapshot.
        CalculateMonStats(&gPlayerParty[0]);

        // Opponent mon sprite -- matches reshow_battle_screen.c's own LoadBattlerSpriteGfx(1) +
        // CreateBattlerSprite(1) sequence for a real singles opponent exactly, including the
        // sBattler/sSpeciesId (data[0]/data[2]) fields SpriteCB_FaintOpponentMon reads later.
        BattleLoadOpponentMonSpriteGfx(&gEnemyParty[0], MILESTONE_BATTLER_ID);
        SetMultiuseSpriteTemplateToPokemon(species, MILESTONE_BATTLER_ID);
        // See the player mon's own comment on this exact line further down for why: needed here
        // too now that the wasCaught path (BSTATE_CATCH_SHRINK) drives this exact sprite's scale
        // by hand via SetSpriteRotScale -- without it, real battle's own auto-triggered "zoom in"
        // affine anim (started automatically by CreateSprite below, since this template's own
        // affineMode is on) would silently fight the shrink every frame.
        gMultiuseSpriteTemplate.affineAnims = gDummySpriteAffineAnimTable;
        posY = GetBattlerSpriteDefault_Y(MILESTONE_BATTLER_ID);
        task->tOpponentSpriteId = CreateSprite(&gMultiuseSpriteTemplate,
            GetBattlerSpriteCoord(MILESTONE_BATTLER_ID, BATTLER_COORD_X_2), posY,
            GetBattlerSpriteSubpriority(MILESTONE_BATTLER_ID));
        gBattlerSpriteIds[MILESTONE_BATTLER_ID] = task->tOpponentSpriteId;
        gSprites[task->tOpponentSpriteId].oam.paletteNum = MILESTONE_BATTLER_ID;
        // gSpriteTemplates_Battlers[]'s own OAM (gOamData_BattlerOpponent, pokemon.c) is affine
        // (real battle's own battle-start zoom-in effect) -- same class of issue as the catch
        // scene's own trainer sprite above (see its comment): needs an affine matrix slot real
        // battle allocates as part of its own init that this scene never sets up, so left as
        // affine with no matrix allocated the sprite doesn't render at all. Confirmed live (both
        // mon sprites were invisible for the whole scene). No zoom effect needed here anyway.
        gSprites[task->tOpponentSpriteId].oam.affineMode = ST_OAM_AFFINE_OFF;
        gSprites[task->tOpponentSpriteId].callback = SpriteCallbackDummy;
        gSprites[task->tOpponentSpriteId].data[0] = MILESTONE_BATTLER_ID;
        gSprites[task->tOpponentSpriteId].data[2] = species;
        StartSpriteAnim(&gSprites[task->tOpponentSpriteId], 0);

        // Player's own mon sprite -- matches LoadBattlerSpriteGfx(0) + CreateBattlerSprite(0)'s
        // own plain "player's own Pokemon is out" branch (not the Safari/Old-Man/Starter special
        // cases, which put the player's trainer sprite there instead).
        BattleLoadPlayerMonSpriteGfx(&gPlayerParty[0], 0);
        SetMultiuseSpriteTemplateToPokemon(playerSpecies, B_POSITION_PLAYER_LEFT);
        // gMonSpritesGfxPtr->templates[] carries real battle's own affine OAM (the "zoom in" intro
        // effect) -- since its affineMode is already on at the moment CreateSprite runs,
        // CreateSprite's own CreateSpriteAt automatically calls InitSpriteAffineAnim on it
        // regardless of anything set afterward, which arms affineAnimBeginning. The real zoom
        // anim then starts on the NEXT frame, animating whatever matrix gSprites[...].oam.matrixNum
        // points to AT THAT MOMENT -- which, without this line, ends up being the matrix this
        // scene allocates for MILESTONE_ALLY_MON_SCALE below once that runs, so the real battle's
        // own zoom sequence was silently overwriting the manual scale every single frame right
        // after it was set (confirmed live -- the value never had any visible effect at all,
        // however extreme). Swapping to the dummy table keeps InitSpriteAffineAnim's own
        // automatic call harmless (nothing left to animate), matching the trainer sprite's own
        // affineAnims override below for the same underlying reason.
        gMultiuseSpriteTemplate.affineAnims = gDummySpriteAffineAnimTable;
        posY = GetBattlerSpriteDefault_Y(0) + 15; // nudged down from the real battle position to read better next to the trainer sprite
        task->tPlayerSpriteId = CreateSprite(&gMultiuseSpriteTemplate,
            GetBattlerSpriteCoord(0, BATTLER_COORD_X_2) - 5, posY, GetBattlerSpriteSubpriority(0));
        gBattlerSpriteIds[0] = task->tPlayerSpriteId;
        gSprites[task->tPlayerSpriteId].oam.paletteNum = 0;
        gSprites[task->tPlayerSpriteId].callback = SpriteCallbackDummy;
        gSprites[task->tPlayerSpriteId].data[0] = 0;
        gSprites[task->tPlayerSpriteId].data[2] = playerSpecies;
        StartSpriteAnim(&gSprites[task->tPlayerSpriteId], 0);

        if (MILESTONE_ALLY_MON_SCALE == 0x100)
        {
            // See the opponent sprite's own comment above -- same reasoning, no scale needed here.
            gSprites[task->tPlayerSpriteId].oam.affineMode = ST_OAM_AFFINE_OFF;
            task->tPlayerMonMatrixNum = 0xFF;
        }
        else
        {
            // Same technique as the catch scene's own STATE_CATCH_SHRINK effect: real affine
            // matrix (double mode, so the bounding box grows/shrinks with the sprite instead of
            // clipping), recentered via CalcCenterToCornerVec, scaled via SetSpriteRotScale.
            task->tPlayerMonMatrixNum = AllocOamMatrix();
            if (task->tPlayerMonMatrixNum != 0xFF)
            {
                gSprites[task->tPlayerSpriteId].oam.matrixNum = task->tPlayerMonMatrixNum;
                gSprites[task->tPlayerSpriteId].oam.affineMode = ST_OAM_AFFINE_DOUBLE;
                CalcCenterToCornerVec(&gSprites[task->tPlayerSpriteId], gSprites[task->tPlayerSpriteId].oam.shape,
                    gSprites[task->tPlayerSpriteId].oam.size, ST_OAM_AFFINE_DOUBLE);
                SetSpriteRotScale(task->tPlayerSpriteId, MILESTONE_ALLY_MON_SCALE, MILESTONE_ALLY_MON_SCALE, 0);
            }
        }

        // The player's own trainer sprite, standing with their mon -- same technique as the catch
        // scene's own trainer above (SetMultiuseSpriteTemplateToTrainerBack, then override to a
        // plain non-affine OAM, since this scene has no affine matrix slot allocated for it and
        // doesn't need the battle-style zoom animation anyway).
        LoadCompressedPalette(gTrainerBackPicPaletteTable[gSaveBlock2Ptr->playerGender].data, OBJ_PLTT_ID(2), PLTT_SIZE_4BPP);
        SetMultiuseSpriteTemplateToTrainerBack(gSaveBlock2Ptr->playerGender, B_POSITION_PLAYER_LEFT);
        gMultiuseSpriteTemplate.paletteTag = TAG_NONE;
        gMultiuseSpriteTemplate.oam = &sOamData_TrainerNonAffine;
        gMultiuseSpriteTemplate.affineAnims = gDummySpriteAffineAnimTable;
        // Subpriority 29, one below GetBattlerSpriteSubpriority(0)'s own 30 for the player-side
        // mon slot -- lower subpriority renders further forward, so if the two sprites overlap
        // the trainer reads as standing in front of their own mon.
        task->tBattleTrainerSpriteId = CreateSprite(&gMultiuseSpriteTemplate, (MILESTONE_BATTLE_TRAINER_X + 10), MILESTONE_BATTLE_TRAINER_Y, 29);
        gSprites[task->tBattleTrainerSpriteId].oam.paletteNum = 2;
        gSprites[task->tBattleTrainerSpriteId].callback = SpriteCallbackDummy; // see the catch scene's own comment on SpriteCB_AllyMon above

        // Opponent's own trainer sprite, only for a trainer-battle recreation (milestone->trainerId
        // is TRAINER_NONE for a wild encounter -- no trainer, no sprite). CreateTrainerSprite
        // (field_effect.c) loads gTrainers[...].trainerPic's own static front portrait straight
        // from gTrainerFrontPicTable/gTrainerFrontPicPaletteTable via the normal tag-based sprite
        // palette/tile allocator (LoadCompressedSpritePaletteOverrideBuffer/
        // LoadCompressedSpriteSheetOverrideBuffer) -- unlike every other sprite in this scene, its
        // own paletteNum gets assigned automatically by that allocator, not written by hand, so it
        // must NOT be overridden afterward. Its slot is already correctly tag-tracked the moment it
        // loads (no gReservedSpritePaletteCount bump needed to "protect" it -- nothing later in
        // this scene allocates a NEW tagged palette that could land on it anyway, since the ball/
        // particle path only ever runs for a caught wasCaught scene, never a trainer battle).
        //
        // Critically, gReservedSpritePaletteCount must NOT be raised past this point at all:
        // CreateBattlerHealthboxSprites below still needs to look up the healthbox/healthbar
        // palettes BattleLoadAllHealthBoxesGfxAtOnce already loaded earlier in this same state,
        // and CreateSpriteAt's own tag resolution (sprite.c) does
        // `sprite->oam.paletteNum = IndexOfSpritePaletteTag(template->paletteTag);` with NO check
        // for the "not found" sentinel (0xFF) -- IndexOfSpritePaletteTag's own search always starts
        // at gReservedSpritePaletteCount, so raising it past where those palettes actually live
        // makes the lookup miss them entirely, and the unchecked 0xFF gets truncated straight into
        // the 4-bit paletteNum bitfield as 15, landing both healthbox sprites on whatever
        // unrelated/uninitialized data happens to sit in slot 15 instead of their real colors --
        // confirmed live (this was the actual cause of the grayed-out healthbox bug, not the
        // sprite's mere presence).
        if (milestone->trainerId != TRAINER_NONE)
        {
            sBattleMilestoneOpponentTrainerSpriteId = CreateTrainerSprite(gTrainers[milestone->trainerId].trainerPic,
                MILESTONE_BATTLE_OPPONENT_TRAINER_X, MILESTONE_BATTLE_OPPONENT_TRAINER_Y,
                GetBattlerSpriteSubpriority(MILESTONE_BATTLER_ID) - 1, gDecompressionBuffer);

            if (sBattleMilestoneOpponentTrainerSpriteId != MAX_SPRITES)
            {
                // OAM priority beats subpriority, so the default 0 rendered this in front of the mon; 3 puts it behind the mon but still in front of the terrain/header BGs.
                gSprites[sBattleMilestoneOpponentTrainerSpriteId].oam.priority = 3;
            }
        }

        // Placeholder fill in the header bar's own color, same reasoning as the catch scene
        // above -- the terrain graphic doesn't extend into WIN_MILESTONE_TEXT's screen area, so
        // without this it shows raw black (or worse, leftover heap garbage from whatever window
        // last used this memory) for the whole attack/drain/faint sequence until BSTATE_SHOW_TEXT
        // finally draws the real box.
        FillWindowPixelBuffer(WIN_MILESTONE_TEXT, PIXEL_FILL(15));
        PutWindowTilemap(WIN_MILESTONE_TEXT);
        CopyWindowToVram(WIN_MILESTONE_TEXT, COPYWIN_FULL);

        // Both healthboxes -- the same real sequence the catch scene above already uses for the
        // opponent side alone, now done for both battlers.
        task->tOpponentHealthboxId = CreateBattlerHealthboxSprites(MILESTONE_BATTLER_ID);
        gHealthboxSpriteIds[MILESTONE_BATTLER_ID] = task->tOpponentHealthboxId;
        InitBattlerHealthboxCoords(MILESTONE_BATTLER_ID);
        SetHealthboxSpriteVisible(task->tOpponentHealthboxId);
        UpdateHealthboxAttribute(task->tOpponentHealthboxId, &gEnemyParty[0], HEALTHBOX_ALL);

        task->tPlayerHealthboxId = CreateBattlerHealthboxSprites(0);
        gHealthboxSpriteIds[0] = task->tPlayerHealthboxId;
        InitBattlerHealthboxCoords(0);
        SetHealthboxSpriteVisible(task->tPlayerHealthboxId);
        UpdateHealthboxAttribute(task->tPlayerHealthboxId, &gPlayerParty[0], HEALTHBOX_ALL);

        // Force both back off screen immediately -- CreateBattlerHealthboxSprites' own sprites
        // default to visible the instant they're created, and unlike the mon/trainer/ball sprites
        // below (whose own graphics only exist once actually drawn), UpdateHealthboxAttribute
        // just wrote real HP/level/nickname tile data straight into VRAM (a direct write, not
        // buffered through the deferred OAM/sprite pipeline SetVBlankCallback(NULL) above is
        // holding back) -- so the healthbox is fully ready to render a frame or more before
        // SetVBlankCallback/BeginNormalPaletteFade below actually take effect, flashing at full
        // brightness on an otherwise still-black screen. Revealed again once the fade is
        // definitely active, at the top of BSTATE_WAIT_FADE_IN.
        SetHealthboxSpriteInvisible(task->tOpponentHealthboxId);
        SetHealthboxSpriteInvisible(task->tPlayerHealthboxId);

        if (task->tPlaybackMode)
            DrawMilestoneQuestLogHeader(task->tRemainingCount);

        ApplyQuestLogTintIfNeeded();

        SetVBlankCallback(VBlankCB_QuestLogMilestoneScene);
        BeginNormalPaletteFade(PALETTES_ALL, 0, 16, 0, RGB_BLACK);
        task->tState = BSTATE_WAIT_FADE_IN;
        break;
    }

    case BSTATE_WAIT_FADE_IN:
        // See BSTATE_CREATE_SPRITES_AND_UI's own comment on the matching SetHealthboxSpriteInvisible
        // calls -- by now SetVBlankCallback/BeginNormalPaletteFade are both definitely active, so
        // revealing them here has them fade in properly with everything else instead of flashing
        // ahead of it. Harmless to call every frame this state is active.
        SetHealthboxSpriteVisible(task->tOpponentHealthboxId);
        SetHealthboxSpriteVisible(task->tPlayerHealthboxId);
        if (!gPaletteFade.active)
        {
            task->tTimer = 20;
            task->tBattleTextRevealTimer = 30; // ~0.5s at 60fps
            task->tState = BSTATE_ATTACK_START;
        }
        break;

    case BSTATE_ATTACK_START:
        if (task->tTimer != 0)
        {
            task->tTimer--;
            break;
        }
        if (milestone->causeType == MILESTONE_CAUSE_MOVE && IsMilestoneMoveAnimSafe(milestone->finishingMove))
        {
            gBattlerAttacker = 0;
            gBattlerTarget = MILESTONE_BATTLER_ID;
            DoMoveAnim(milestone->finishingMove);
            task->tState = BSTATE_ATTACK_WAIT;
        }
        else if (!milestone->wasCaught)
        {
            // Real battle's own "took damage" blink+shake reaction (BSTATE_ATTACK_FLASH_FALLBACK
            // below) is cause-independent -- a status/weather tick gets the exact same hit
            // reaction a move does; the only real difference is the animation that plays BEFORE
            // it (which this scene already can't show either way, move or status/weather, per
            // IsMilestoneMoveAnimSafe's own comment). Applies to MILESTONE_CAUSE_PASSIVE now too,
            // not just MILESTONE_CAUSE_MOVE.
            task->tTimer = 0;
            task->tState = BSTATE_ATTACK_FLASH_FALLBACK;
        }
        else
        {
            // wasCaught: no "took damage" flash/shake here -- a mon about to be caught isn't being
            // beaten down for the recap the way the faint ending's own mon is; straight into the
            // same beat BSTATE_ATTACK_WAIT itself uses before the HP bar drains.
            task->tTimer = 20;
            task->tState = BSTATE_ATTACK_PAUSE;
        }
        break;

    case BSTATE_ATTACK_WAIT:
        if (gAnimScriptActive)
            gAnimScriptCallback();
        else
        {
            task->tTimer = 20; // beat between the hit connecting and the HP bar actually draining
            task->tState = BSTATE_ATTACK_PAUSE;
        }
        break;

    // Fallback for the faint ending only (see IsMilestoneMoveAnimSafe) -- real battle's own actual
    // "took damage" cue instead of a real move/status/weather-animation script: the target sprite
    // blinks on/off 4 times (DoHitAnimBlinkSpriteEffect, battle_controller_opponent.c -- static
    // per-controller, so reimplemented here rather than called directly, but the exact same
    // 32-frame/toggle-every-4th-frame timing) plus the healthbox's own small shake
    // (DoHitAnimHealthboxEffect, pokeball.c, already public). Toggling .invisible needs no palette
    // work at all, so it's naturally tint-safe -- no gGlobalFieldTintMode special-casing needed the
    // way the old white-blend version required. No SE here -- this scene stays silent throughout,
    // same as normal quest log playback (see the catch scene's own m4aSongNumStop(SE_BALL_OPEN)
    // comment for the same rule applied there).
    case BSTATE_ATTACK_FLASH_FALLBACK:
        if (task->tTimer == 0)
        {
            DoHitAnimHealthboxEffect(MILESTONE_BATTLER_ID);
        }
        if ((task->tTimer % 4) == 0)
            gSprites[task->tOpponentSpriteId].invisible ^= 1;
        task->tTimer++;
        if (task->tTimer >= 32)
        {
            gSprites[task->tOpponentSpriteId].invisible = FALSE;
            task->tTimer = 20; // beat between the hit connecting and the HP bar actually draining
            task->tState = BSTATE_ATTACK_PAUSE;
        }
        break;

    // Real battle never has the hit, HP drain, and faint all land on the same frame -- this and
    // BSTATE_FAINT_PAUSE below give each transition its own short beat instead.
    case BSTATE_ATTACK_PAUSE:
        if (--task->tTimer == 0)
        {
            if (milestone->wasCaught)
            {
                // No animated HP drain on the catch ending -- BSTATE_CREATE_SPRITES_AND_UI
                // already drew the healthbox at opponentHP (its real resting value; see that
                // state's own comment), so there's nothing left to animate down to. Running the
                // drain machinery anyway would still work numerically (oldVal == restingHP,
                // receivedValue == 0), but SetBattleBarStruct always resets its *visual* start
                // point to oldVal == opponentMaxHP regardless of what's already on screen --
                // producing a jump-to-full-then-drop flash of its own, the same "getting damage"
                // look the flash/shake fallback above was already removed for on this ending.
                task->tTimer = 30; // beat between the attack settling and the throw sequence
                task->tState = BSTATE_THROW_BALL;
            }
            else
            {
                task->tState = BSTATE_HP_DRAIN_START;
            }
        }
        break;

    // Drains from opponentHP (its real pre-hit snapshot -- BSTATE_CREATE_SPRITES_AND_UI already
    // drew the healthbox at this exact width, see that state's own comment) down to 0 -- faint
    // ending only. Using opponentMaxHP here instead, like this used to, hits the same
    // SetBattleBarStruct-always-resets-the-visual-start-point issue already fixed for the catch
    // ending's own HP bar: it'd force a jump to full before draining, regardless of what was
    // already on screen, even when the real pre-hit HP wasn't full. The catch ending skips this
    // whole state pair -- see BSTATE_ATTACK_PAUSE's own comment above.
    case BSTATE_HP_DRAIN_START:
    {
        u16 zeroHP = 0;

        SetMonData(&gEnemyParty[0], MON_DATA_HP, &zeroHP);
        SetBattleBarStruct(MILESTONE_BATTLER_ID, task->tOpponentHealthboxId,
            milestone->opponentMaxHP, milestone->opponentHP, milestone->opponentHP);
        task->tState = BSTATE_HP_DRAIN_WAIT;
        break;
    }

    case BSTATE_HP_DRAIN_WAIT:
        if (MoveBattleBar(MILESTONE_BATTLER_ID, task->tOpponentHealthboxId, HEALTH_BAR, 0) == -1)
        {
            task->tTimer = 30; // beat between the bar settling and the faint sequence
            task->tState = BSTATE_FAINT_PAUSE;
        }
        break;

    case BSTATE_FAINT_PAUSE:
        if (--task->tTimer == 0)
            task->tState = BSTATE_FAINT_START;
        break;

    case BSTATE_FAINT_START:
        SpriteCB_FaintOpponentMon(&gSprites[task->tOpponentSpriteId]);
        task->tState = BSTATE_FAINT_WAIT;
        break;

    case BSTATE_FAINT_WAIT:
        // SpriteCB_FaintOpponentMon's own callback chain (battle_main.c) destroys the sprite
        // itself once the sink animation finishes -- same completion check
        // HideHealthboxAfterMonFaint (battle_controller_opponent.c) uses for the real thing.
        if (!gSprites[task->tOpponentSpriteId].inUse)
        {
            SetHealthboxSpriteInvisible(task->tOpponentHealthboxId);
            task->tState = BSTATE_SHOW_TEXT;
        }
        break;

    // wasCaught path from here on -- same shape as the catch scene's own STATE_THROW_BALL through
    // STATE_CATCH_BOUNCE above (see those for the full "why" comments on each piece; only the
    // sprite/position references differ here), reimplemented rather than shared per this file's
    // own "separate task function" precedent. The player's own trainer sprite
    // (task->tBattleTrainerSpriteId) does the throwing -- the ally mon's job already ended when it
    // drained the HP bar above.
    case BSTATE_THROW_BALL:
        if (task->tTimer != 0)
        {
            task->tTimer--;
            break;
        }
        // milestone->ballId -- see the catch scene's own comment on its equivalent LoadBallGfx
        // call for why this isn't always BALL_POKE.
        LoadBallGfx(GetMilestoneBallId(milestone));
        ApplyQuestLogTintIfNeeded();
        task->tBattleBallSpriteId = CreateSprite(&gBallSpriteTemplates[GetMilestoneBallId(milestone)],
            MILESTONE_BATTLE_TRAINER_X - 17,
            MILESTONE_BATTLE_TRAINER_Y + (gSaveBlock2Ptr->playerGender == FEMALE ? 13 : 11),
            0);
        gSprites[task->tBattleBallSpriteId].oam.priority = 1; // see the catch scene's own comment on this exact line
        gSprites[task->tBattleBallSpriteId].callback = SpriteCallbackDummy;
        SpriteCB_PlayerThrowInit(&gSprites[task->tBattleTrainerSpriteId]);
        task->tState = BSTATE_WAIT_BALL_RELEASE;
        break;

    case BSTATE_WAIT_BALL_RELEASE:
        if (gSprites[task->tBattleTrainerSpriteId].animCmdIndex >= 1)
        {
            gSprites[task->tBattleBallSpriteId].sTransl_Speed = 34;
            // Real, raw sBattlerCoords base Y for the opponent slot (not the elevation-adjusted
            // GetBattlerSpriteCoord(..., BATTLER_COORD_Y_PIC_OFFSET) gSprites[tOpponentSpriteId].y
            // holds) -- same distinction the catch scene's own comment on this line explains.
            gSprites[task->tBattleBallSpriteId].sTransl_DestX = gSprites[task->tOpponentSpriteId].x;
            gSprites[task->tBattleBallSpriteId].sTransl_DestY =
                GetBattlerSpriteCoord(MILESTONE_BATTLER_ID, BATTLER_COORD_Y) - 16;
            gSprites[task->tBattleBallSpriteId].sTransl_ArcAmpl = -40;
            InitAnimArcTranslation(&gSprites[task->tBattleBallSpriteId]);
            task->tState = BSTATE_BALL_ARC;
        }
        break;

    case BSTATE_BALL_ARC:
        if (TranslateAnimHorizontalArc(&gSprites[task->tBattleBallSpriteId]))
        {
            struct Sprite *ball = &gSprites[task->tBattleBallSpriteId];

            ball->x += ball->x2;
            ball->y += ball->y2;
            ball->x2 = 0;
            ball->y2 = 0;

            sMilestoneParticleTaskId = AnimateBallOpenParticles(ball->x, ball->y - 5, 1, 28, GetMilestoneBallId(milestone));
            m4aSongNumStop(SE_BALL_OPEN);
            ApplyQuestLogTintIfNeeded();

            if (gGlobalFieldTintMode == QL_TINT_NONE)
                sMilestoneFadeTaskId = LaunchBallFadeMonTask(FALSE, gSprites[task->tOpponentSpriteId].oam.paletteNum, 0, GetMilestoneBallId(milestone));
            StartSpriteAnim(ball, 1);

            task->tTimer = 0;
            task->tState = BSTATE_CATCH_PAUSE;
        }
        break;

    case BSTATE_CATCH_PAUSE:
        task->tTimer++;
        if (task->tTimer >= 10)
        {
            u8 matrixNum = AllocOamMatrix();
            if (matrixNum != 0xFF)
            {
                gSprites[task->tOpponentSpriteId].oam.matrixNum = matrixNum;
                gSprites[task->tOpponentSpriteId].oam.affineMode = ST_OAM_AFFINE_DOUBLE;
                CalcCenterToCornerVec(&gSprites[task->tOpponentSpriteId], gSprites[task->tOpponentSpriteId].oam.shape,
                    gSprites[task->tOpponentSpriteId].oam.size, ST_OAM_AFFINE_DOUBLE);
                SetSpriteRotScale(task->tOpponentSpriteId, 0x100, 0x100, 0);
            }

            {
                s32 distance = gSprites[task->tOpponentSpriteId].y - gSprites[task->tBattleBallSpriteId].y;
                task->tBattleShrinkDelta = (distance * 256) / 28;
            }

            task->tTimer = 0;
            task->tState = BSTATE_CATCH_SHRINK;
        }
        break;

    case BSTATE_CATCH_SHRINK:
        task->tTimer++;
        gSprites[task->tOpponentSpriteId].y2 = -((task->tTimer * task->tBattleShrinkDelta) >> 8);
        if (task->tTimer >= 28)
        {
            struct Sprite *ball = &gSprites[task->tBattleBallSpriteId];

            gSprites[task->tOpponentSpriteId].invisible = TRUE;
            if (gSprites[task->tOpponentSpriteId].oam.affineMode != ST_OAM_AFFINE_OFF)
                FreeOamMatrix(gSprites[task->tOpponentSpriteId].oam.matrixNum);
            gSprites[task->tOpponentSpriteId].oam.affineMode = ST_OAM_AFFINE_OFF;
            // Caught, not fainted, but the healthbox still shouldn't linger once its mon is gone
            // -- same call the BSTATE_FAINT_WAIT path above makes.
            SetHealthboxSpriteInvisible(task->tOpponentHealthboxId);

            StartSpriteAnim(ball, 2);
            ball->y += Cos(0, 40);
            // See the catch scene's own identical comment on this exact line above -- keeps the
            // rendered position continuous across the state transition instead of a one-frame
            // "teleport to the ground and back" glitch.
            ball->y2 = -Cos(0, 40);
            ball->data[3] = 0;
            ball->data[4] = 40;
            ball->data[5] = 0;

            task->tState = BSTATE_CATCH_BOUNCE;
        }
        else
        {
            s16 scale = 0x100 + task->tTimer * 0x20;
            SetSpriteRotScale(task->tOpponentSpriteId, scale, scale, 0);
        }
        break;

    case BSTATE_CATCH_BOUNCE:
    {
        struct Sprite *ball = &gSprites[task->tBattleBallSpriteId];
        bool8 lastBounce = FALSE;

        switch (ball->data[3] & 0xFF)
        {
        case 0:
            ball->y2 = -Cos(ball->data[5], ball->data[4]);
            ball->data[5] += (ball->data[3] >> 8) + 4;
            if (ball->data[5] >= 64)
            {
                ball->data[4] -= 10;
                ball->data[3] += 257;
                if ((ball->data[3] >> 8) == 4)
                    lastBounce = TRUE;
            }
            break;
        case 1:
            ball->y2 = -Cos(ball->data[5], ball->data[4]);
            ball->data[5] -= (ball->data[3] >> 8) + 4;
            if (ball->data[5] <= 0)
            {
                ball->data[5] = 0;
                ball->data[3] &= ~0xFF;
            }
            break;
        }

        if (lastBounce)
        {
            ball->y2 = 0;
            task->tState = BSTATE_SHOW_TEXT;
        }
        break;
    }

    case BSTATE_SHOW_TEXT:
        if (!task->tBattleTextShown)
        {
            ShowBattleMilestoneRecapText(milestone, def);
            task->tBattleTextShown = TRUE;
        }
        task->tTimer = 120; // 2 seconds at 60fps -- auto-advance countdown, same as the catch
                             // scene's own STATE_SHOW_TEXT/STATE_WAIT_INPUT above
        task->tState = BSTATE_WAIT_INPUT;
        break;

    case BSTATE_WAIT_INPUT:
        // Don't accept input or count down the auto-advance while the text is still scrolling in
        // -- the 2-second timer above was tuned for the milestone system's own short texts; a
        // longer one (e.g. a scene-sourced wild encounter's own original-wording text) could
        // otherwise still be printing when the fixed timer fires, fading the scene out before the
        // player finishes reading it. tTimer only starts actually counting down once printing is
        // done, so it always gets the same full 2 seconds afterward regardless of text length.
        if (IsTextPrinterActive(WIN_MILESTONE_TEXT))
            break;
        if (JOY_NEW(A_BUTTON | B_BUTTON) || --task->tTimer == 0)
        {
            // JOY_NEW(B_BUTTON) reads FALSE here if the auto-advance timer is what fired instead
            // of a button press, correctly treating that as a normal A-style advance.
            task->tBattleAbortPlayback = JOY_NEW(B_BUTTON);
            BeginNormalPaletteFade(PALETTES_ALL, 0, 0, 16, RGB_BLACK);
            task->tState = BSTATE_FADE_OUT;
        }
        break;

    case BSTATE_FADE_OUT:
        task->tState = BSTATE_WAIT_FADE_OUT;
        break;

    case BSTATE_WAIT_FADE_OUT:
        if (!gPaletteFade.active)
            task->tState = BSTATE_CLEANUP;
        break;

    case BSTATE_CLEANUP:
    {
        bool8 playbackMode = task->tPlaybackMode;
        bool8 abortPlayback = task->tBattleAbortPlayback;

        if (sMilestoneParticleTaskId != 0xFF)
        {
            DestroyTask(sMilestoneParticleTaskId);
            sMilestoneParticleTaskId = 0xFF;
        }
        if (sMilestoneFadeTaskId != 0xFF)
        {
            DestroyTask(sMilestoneFadeTaskId);
            sMilestoneFadeTaskId = 0xFF;
        }

        // The faint path already destroys the opponent sprite; only DestroySprite it here if
        // that path was somehow never reached (not expected, but cheap to guard against). Also
        // covers the wasCaught path, which only makes the sprite invisible (BSTATE_CATCH_SHRINK),
        // never destroys it -- same as the faint path's own healthbox-only teardown there.
        //
        // Free the catch-shrink matrix if skipped before its own normal free point ran.
        if (gSprites[task->tOpponentSpriteId].oam.affineMode != ST_OAM_AFFINE_OFF)
            FreeOamMatrix(gSprites[task->tOpponentSpriteId].oam.matrixNum);
        if (gSprites[task->tOpponentSpriteId].inUse)
            DestroySprite(&gSprites[task->tOpponentSpriteId]);
        if (task->tPlayerMonMatrixNum != 0xFF)
            FreeOamMatrix(task->tPlayerMonMatrixNum);
        DestroySprite(&gSprites[task->tPlayerSpriteId]);
        DestroySprite(&gSprites[task->tBattleTrainerSpriteId]);

        // Opponent's own trainer sprite -- only ever created for a trainer battle (see
        // BSTATE_CREATE_SPRITES_AND_UI's own comment above); guarded on the sentinel rather than
        // milestone->trainerId again, same style the ball sprite's own guard just below uses.
        // Unlike every other sprite's own tiles/palette here (all reused across every scene
        // instance via fixed shared tags), CreateTrainerSprite's own tile/palette tags are keyed
        // by trainerPic (a different trainer next time), so they get freed here rather than left
        // for the next scene instance to silently reuse (or fail to, for a different trainer).
        if (sBattleMilestoneOpponentTrainerSpriteId != MAX_SPRITES)
        {
            u8 trainerPicId = gTrainers[milestone->trainerId].trainerPic;
            DestroySprite(&gSprites[sBattleMilestoneOpponentTrainerSpriteId]);
            FreeSpriteTilesByTag(gTrainerFrontPicTable[trainerPicId].tag);
            FreeSpritePaletteByTag(gTrainerFrontPicPaletteTable[trainerPicId].tag);
            sBattleMilestoneOpponentTrainerSpriteId = MAX_SPRITES;
        }

        // wasCaught only -- see BSTATE_THROW_BALL onward. Guarded on the sprite still being in
        // use (rather than unconditionally, the way the catch scene's own STATE_CLEANUP can,
        // since that scene always creates a ball) so a skip pressed before BSTATE_THROW_BALL ever
        // runs doesn't try to destroy a sprite ID that was never actually allocated.
        if (milestone->wasCaught && task->tBattleBallSpriteId < MAX_SPRITES && gSprites[task->tBattleBallSpriteId].inUse)
        {
            DestroySprite(&gSprites[task->tBattleBallSpriteId]);
            FreeBallGfx(GetMilestoneBallId(milestone));
        }

        DestoryHealthboxSprite(task->tOpponentHealthboxId);
        DestoryHealthboxSprite(task->tPlayerHealthboxId);
        FreeSpriteTilesByTag(TAG_HEALTHBOX_PLAYER1_TILE);
        FreeSpriteTilesByTag(TAG_HEALTHBOX_OPPONENT1_TILE);
        FreeSpriteTilesByTag(TAG_HEALTHBAR_PLAYER1_TILE);
        FreeSpriteTilesByTag(TAG_HEALTHBAR_OPPONENT1_TILE);
        FreeSpritePaletteByTag(TAG_HEALTHBOX_PAL);
        FreeSpritePaletteByTag(TAG_HEALTHBAR_PAL);
        FreeBattleSpritesData();
        FreeMonSpritesGfx();
        FREE_AND_SET_NULL(gBattleAnimBgTileBuffer);
        FREE_AND_SET_NULL(gBattleAnimBgTilemapBuffer);
        gReservedSpritePaletteCount = 0;
        gBattlersCount = 0;

        // Restore the player's real party slot 0 -- see sBattleMilestoneBackupPlayerMon's own
        // comment above.
        gPlayerParty[0] = sBattleMilestoneBackupPlayerMon;

        FreeAllWindowBuffers();
        DestroyTask(taskId);

        // A (advance) vs B (abandon the rest of the recap) -- see this scene's own skip-check
        // comment above and the catch scene's matching STATE_CLEANUP for the full explanation.
        if (playbackMode)
        {
            if (abortPlayback)
                QuestLog_AbortPlayback_();
            else
                QuestLog_AdvancePlayhead_();
        }
        else
        {
            SetMainCallback2(CB2_ReturnToFieldContinueScript);
        }
        break;
    }
    }
}

// Test scaffolding only: seeds a plausible starter-catch milestone record and immediately
// launches the scene, so the save-data pipeline can be exercised without hand-assembling a
// struct from script commands. No real trigger site calls this.
void DebugSeedAndShowTestMilestone(void)
{
    struct QuestLogMilestone data = {};

    data.personality = 0; // even personality -> non-shiny by default for this quick test
    data.otId = gSaveBlock2Ptr->playerTrainerId[0]
              | (gSaveBlock2Ptr->playerTrainerId[1] << 8)
              | (gSaveBlock2Ptr->playerTrainerId[2] << 16)
              | (gSaveBlock2Ptr->playerTrainerId[3] << 24);
    data.species = SPECIES_MARIE;
    StringCopy(data.nickname, gSpeciesNames[SPECIES_MARIE]);
    data.level = 5;
    data.opponentHP = 12;
    data.opponentMaxHP = 20;
    data.type = MILESTONE_TYPE_STARTER_CATCH;
    data.causeType = MILESTONE_CAUSE_MOVE;

    UnlockMilestone(MILESTONE_STARTER_CATCH, &data);

    VarSet(VAR_0x8004, MILESTONE_STARTER_CATCH);
    TriggerQuestLogMilestone();
}

// Test scaffolding only: seeds a plausible MILESTONE_TYPE_BATTLE record (player's starter
// finishing off a wild RATTATA with Tackle) and immediately launches the scene, for fast
// iteration without needing a real battle. No real trigger site calls this.
void DebugSeedAndShowTestBattleMilestone(void)
{
    struct QuestLogMilestone data = {};

    data.type = MILESTONE_TYPE_BATTLE;
    data.causeType = MILESTONE_CAUSE_MOVE;
    data.finishingMove = MOVE_TACKLE;
    data.trainerId = TRAINER_NONE;

    data.species = SPECIES_RATTATA;
    data.personality = 0;
    // otId = 0 together with personality = 0 rolls shiny (GET_SHINY_VALUE lands below the shiny
    // threshold when both inputs are zero) -- confirmed live. Use the player's own trainer ID
    // instead, same as the starter-catch debug seed's own otId, so this stays non-shiny.
    data.otId = gSaveBlock2Ptr->playerTrainerId[0]
              | (gSaveBlock2Ptr->playerTrainerId[1] << 8)
              | (gSaveBlock2Ptr->playerTrainerId[2] << 16)
              | (gSaveBlock2Ptr->playerTrainerId[3] << 24);
    data.level = 4;
    StringCopy(data.nickname, gSpeciesNames[SPECIES_RATTATA]);
    data.opponentHP = 6;
    data.opponentMaxHP = 14;

    data.playerSpecies = SPECIES_MARIE;
    data.playerPersonality = 0;
    data.playerOtId = gSaveBlock2Ptr->playerTrainerId[0]
                     | (gSaveBlock2Ptr->playerTrainerId[1] << 8)
                     | (gSaveBlock2Ptr->playerTrainerId[2] << 16)
                     | (gSaveBlock2Ptr->playerTrainerId[3] << 24);
    data.playerLevel = 6;
    StringCopy(data.playerNickname, gSpeciesNames[SPECIES_MARIE]);
    data.playerHP = 18;
    data.playerMaxHP = 22;
    data.playerExp = 100; // approximate -- just needs to be a plausible in-progress EXP bar for visual testing

    UnlockMilestone(MILESTONE_IMPORTANT_BATTLE, &data);

    VarSet(VAR_0x8004, MILESTONE_IMPORTANT_BATTLE);
    TriggerQuestLogMilestone();
}

// Test scaffolding only: same seed as DebugSeedAndShowTestBattleMilestone above, but for the
// wasCaught ending instead -- a plausible weakened-but-not-fainted RATTATA caught with the
// player's own starter. No real trigger site calls this.
void DebugSeedAndShowTestBattleCatchMilestone(void)
{
    struct QuestLogMilestone data = {};

    data.type = MILESTONE_TYPE_BATTLE;
    data.wasCaught = TRUE;
    // Matches CaptureLatestBattleMilestoneData's own wasCaught branch (quest_log_battle.c):
    // no finishing move on the caught path, since nothing actually fainted it.
    data.causeType = MILESTONE_CAUSE_MOVE;
    data.finishingMove = MOVE_NONE;
    data.trainerId = TRAINER_NONE;

    data.species = SPECIES_RATTATA;
    data.personality = 0;
    data.otId = gSaveBlock2Ptr->playerTrainerId[0]
              | (gSaveBlock2Ptr->playerTrainerId[1] << 8)
              | (gSaveBlock2Ptr->playerTrainerId[2] << 16)
              | (gSaveBlock2Ptr->playerTrainerId[3] << 24);
    data.level = 4;
    StringCopy(data.nickname, gSpeciesNames[SPECIES_RATTATA]);
    // Real remaining HP, not zero -- a caught mon was never brought to 0.
    data.opponentHP = 5;
    data.opponentMaxHP = 14;

    data.playerSpecies = SPECIES_MARIE;
    data.playerPersonality = 0;
    data.playerOtId = gSaveBlock2Ptr->playerTrainerId[0]
                     | (gSaveBlock2Ptr->playerTrainerId[1] << 8)
                     | (gSaveBlock2Ptr->playerTrainerId[2] << 16)
                     | (gSaveBlock2Ptr->playerTrainerId[3] << 24);
    data.playerLevel = 6;
    StringCopy(data.playerNickname, gSpeciesNames[SPECIES_MARIE]);
    data.playerHP = 18;
    data.playerMaxHP = 22;
    data.playerExp = 100; // approximate -- just needs to be a plausible in-progress EXP bar for visual testing

    UnlockMilestone(MILESTONE_IMPORTANT_BATTLE, &data);

    VarSet(VAR_0x8004, MILESTONE_IMPORTANT_BATTLE);
    TriggerQuestLogMilestone();
}
