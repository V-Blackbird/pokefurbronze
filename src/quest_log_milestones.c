#include "global.h"
#include "gflib.h"
#include "battle.h"
#include "battle_anim.h"
#include "constants/maps.h"
#include "constants/battle.h"
#include "constants/opponents.h"
#include "quest_log_milestones.h"

// Fails to compile if the milestone additions shifted SaveBlock1's total size.
typedef char AssertSaveBlock1SizeUnchanged[(sizeof(struct SaveBlock1) == 0x3d6c) ? 1 : -1];

// QL_GetSceneBattleSnapshot (quest_log.c) reinterprets objectEvents[] as a QuestLogMilestone.
typedef char AssertBattleSnapshotFitsInSceneObjectEvents[
    (sizeof(struct QuestLogMilestone) <= sizeof(((struct QuestLogScene *)0)->objectEvents)) ? 1 : -1];

#include "data/text/quest_log_milestones.h"

// ROM-side per-milestone design data, separate from the save-side captured instance data.
static const struct QuestLogMilestoneDef sQuestLogMilestoneDefs[NUM_QUEST_LOG_MILESTONES] =
{
    [MILESTONE_STARTER_CATCH] =
    {
        .mapId = MAP_KAILO_LAB_YARD,
        .text = gText_QuestLogMilestone_StarterCatch,
        .type = MILESTONE_TYPE_STARTER_CATCH,
        .battleTerrain = BATTLE_TERRAIN_PLAIN,
    },
    [MILESTONE_IMPORTANT_BATTLE] =
    {
        // Hidden NES/TV battle vs TRAINER_BUG_CATCHER_RICK (KailoTown_PlayersHouse_2F_EventScript_Play).
        .mapId = MAP_KAILO_TOWN_PLAYERS_HOUSE_2F,
        .text = gText_QuestLogMilestone_ImportantBattle,
        .type = MILESTONE_TYPE_BATTLE,
        .battleTerrain = BATTLE_TERRAIN_PLAIN,
    },
    [MILESTONE_EVANLYN_BATTLE] =
    {
        // Debug trigger for now -- update mapId once she has a real story location.
        .mapId = MAP_KAILO_TOWN_PLAYERS_HOUSE_2F,
        .text = gText_QuestLogMilestone_RogueBattle,
        .type = MILESTONE_TYPE_BATTLE,
        .battleTerrain = BATTLE_TERRAIN_PLAIN,
    },
};

const struct QuestLogMilestoneDef *GetMilestoneDef(u8 milestoneId)
{
    return &sQuestLogMilestoneDefs[milestoneId];
}

// Runtime scratch buffer; every qualifying battle overwrites it, next milestone trigger commits it.
EWRAM_DATA struct QuestLogMilestone gLatestBattleMilestoneData = {};

// Last fainted battler's pre-faint HP + cause, per side (0 = player, 1 = opponent).
static EWRAM_DATA u16 sPreFaintHP[2] = {};
static EWRAM_DATA u8 sPreFaintCauseType[2] = {};

void QL_RecordPreFaintHP(u8 battlerId, u16 hpBeforeFaint, bool8 isPassiveDamage)
{
    u8 side = (GetBattlerSide(battlerId) == B_SIDE_PLAYER) ? 0 : 1;

    sPreFaintHP[side] = hpBeforeFaint;
    sPreFaintCauseType[side] = isPassiveDamage ? MILESTONE_CAUSE_PASSIVE : MILESTONE_CAUSE_MOVE;
}

u16 QL_GetPreFaintHP(u8 side)
{
    return sPreFaintHP[side];
}

u8 QL_GetPreFaintCauseType(u8 side)
{
    return sPreFaintCauseType[side];
}

static EWRAM_DATA u32 sPreExpGain = 0;

void QL_RecordPreExpGain(u32 expBeforeGain)
{
    sPreExpGain = expBeforeGain;
}

u32 QL_GetPreExpGain(void)
{
    return sPreExpGain;
}

void ResetQuestLogMilestones(void)
{
    memset(gSaveBlock1Ptr->questLogMilestones, 0, sizeof(gSaveBlock1Ptr->questLogMilestones));
    // Shared with normal quest log scenes; ResetQuestLog() doesn't touch it.
    gSaveBlock1Ptr->questLogSeqCounter = 0;
}

bool8 IsMilestoneUnlocked(u8 milestoneId)
{
    return gSaveBlock1Ptr->questLogMilestones[milestoneId].sequence != 0;
}

void UnlockMilestone(u8 milestoneId, const struct QuestLogMilestone *data)
{
    struct QuestLogMilestone *milestone = &gSaveBlock1Ptr->questLogMilestones[milestoneId];

    *milestone = *data;
    milestone->sequence = ++gSaveBlock1Ptr->questLogSeqCounter;
}

struct QuestLogMilestone *GetMilestone(u8 milestoneId)
{
    return &gSaveBlock1Ptr->questLogMilestones[milestoneId];
}
